<p><a href="../README.md"><picture><source media="(prefers-color-scheme: dark)" srcset="logo/logo-dark.svg"><img src="logo/logo.svg" alt="Tempra" height="40"></picture></a></p>

# Learn Tempra

This guide teaches Tempra from the start. You do not need to know another language, but it helps if you have written a little code before. If you come from C++, look for the parts that begin with **C++**: they show what is the same, what is different, and why. The last chapter puts [both languages side by side](#from-c-to-tempra).

All examples here are real. Every one of them is compiled and run whenever Tempra changes, and the lines below an example are what it prints.

If you would rather learn by building something, take the [tutorials](tutorials/README.md): ten real programs, from a calculator for a restaurant bill to a game. They start from zero as well, and lead back here where a chapter explains more.

Three more pages help later. [Errors explained](errors.md) has each kind of error that the compiler finds, with an example and how to do it right. The [reference](reference.md) has every rule of the language in one place, and the [standard library](library/README.md) lists every type and function that comes with it.

1. [First steps](#first-steps)
2. [Values and variables](#values-and-variables)
3. [Text](#text)
4. [Decisions and loops](#decisions-and-loops)
5. [Functions](#functions)
6. [Lists, maps and sets](#lists-maps-and-sets)
7. [Structs](#structs)
8. [Enums](#enums)
9. [When there may be nothing](#when-there-may-be-nothing)
10. [When something goes wrong](#when-something-goes-wrong)
11. [Who owns what](#who-owns-what)
12. [Pointers and memory](#pointers-and-memory)
13. [Classes](#classes)
14. [Interfaces](#interfaces)
15. [Functions as values](#functions-as-values)
16. [Generic code](#generic-code)
17. [Projects, modules and tests](#projects-modules-and-tests)
18. [A whole program](#a-whole-program)
19. [Doing several things at once](#doing-several-things-at-once)
20. [Code that runs while compiling](#code-that-runs-while-compiling)
21. [Using C and C++](#using-c-and-c)
22. [Programs for the web](#programs-for-the-web)
23. [From C++ to Tempra](#from-c-to-tempra)

## First steps

The compiler is a single program called `tempra`. It needs nothing else: no linker, no C++ compiler, no build system. The [README](../README.md#building-the-compiler) says how to build it. Put it somewhere on your `PATH`, or write its full path instead of `tempra` below.

Make a file `hello.tempra` with this in it:

```tempra
import std.console;

void main()
{
    console.printLine("Hello, world!");
}
```
```text
Hello, world!
```

Then run it:

```
tempra run hello.tempra
```

Four things are in there:

- `import std.console;` asks for a part of the standard library. After that, its functions are available with `console.` in front.
- `void main()` is the function where every program starts. `void` means that it gives nothing back.
- The braces hold what the function does. Each one stands on its own line.
- `console.printLine(...)` writes a line. A statement ends with a `;`.

These commands are enough for a long time:

| Command | What it does |
|---|---|
| `tempra run hello.tempra` | Builds the program and runs it |
| `tempra build hello.tempra` | Only builds it, next to the source file |
| `tempra build -O2 hello.tempra` | Builds a fast one |
| `tempra check hello.tempra` | Only looks for errors |
| `tempra format hello.tempra` | Puts the code into the usual style |
| `tempra explain immutable` | Explains the kind of an error, with an example and how to do it right |
| `tempra version` | Says which version of Tempra this is |
| `tempra upgrade` | Gets the newest one |

The first build of a program can take a moment. After that, only what you changed is compiled again.

Tempra also has [its own editor](../ide), which completes code, shows errors while you type, and builds and debugs programs with buttons. If you prefer Visual Studio Code, there is [an extension](../extensions/vscode) that does the same there.

The compiler also gives warnings: about a variable that nothing uses, for example. The program is built anyway. If something has to be there although you do not need it, call it `_`.

A comment begins with `//` and goes to the end of the line. The compiler skips it.

> **C++:** There are no header files, and `import` is not `#include`: nothing is pasted, the order does not matter, and names stay behind the name of the module. Functions can be used above the place where they are written, so there are no forward declarations either.

## Values and variables

A value gets a name with `val`:

```tempra
val name = "Ada";
val age = 36;
val height = 1.68;
console.printLine("{name} is {age} years old and {height} m tall.");
```
```text
Ada is 36 years old and 1.68 m tall.
```

What stands in braces inside of a text is calculated and put in there. The rest of this chapter leaves out the `main` around such lines.

A `val` stays the same forever. If something has to change, it is a `var`:

```tempra
var count = 1;
count = 5;
count += 2;
console.printLine("{count}");
```
```text
7
```

If you try to change a `val`, the compiler says so before the program ever runs:

```tempra
val count = 1;
count = 5; // Error: Cannot assign to 'count', because it is immutable.
```

That is on purpose. Most values never change, and whoever reads the code later can see at once which ones do.

A message of the compiler has more than that. It shows the code, points at other places that have to do with the error, and says what to write instead:

```text
hello.tempra:4:5: error: Cannot assign to 'count', because it is immutable. [immutable]
  3 |     val count = 1;
    |         ----- 'count' is declared here without 'var'.
  4 |     count = 5;
    |     ^^^^^
    = help: Declare 'count' with 'var' instead of 'val'.
1 error. Run 'tempra explain immutable' to learn more.
```

If that does not make it clear, `tempra explain immutable` tells the rule behind it, with an example. The word is the one in brackets.

Instead of `val` and `var` you can write the type. Without `var` in front, it cannot change either:

```tempra
int32 lives = 3;
var float64 speed = 2.5;
speed = 3;
console.printLine("{lives} {speed}");
```
```text
3 3.0
```

### Types

Every value has a type, which says what can be done with it. These are the ones that you need first:

| Type | What it holds | Examples |
|---|---|---|
| `int32` | A whole number, up to about 2 billion | `5`, `-12`, `1_000_000` |
| `int64` | A whole number, up to about 9 quintillion | the same |
| `float64` | A number with a fraction | `1.5`, `6.02e23` |
| `bool` | Yes or no | `true`, `false` |
| `string` | Text | `"Hello"` |
| `char32` | One letter | `'A'`, `'ß'` |
| `usize` | A length or a position | `0`, `12` |

A whole number without a type is an `int32`, and one with a fraction is a `float64`. There are more: `int8`, `int16` and `int128`, all of these with a `u` in front for numbers that are never negative, and `float32` for less precise numbers. In fact any size works, such as `uint3` or `int44`.

### Calculating

`+`, `-`, `*` and `/` do what you expect, and `%` is what a division leaves over. If both numbers are whole, the result of `/` is whole as well:

```tempra
console.printLine("{7 / 2} {7 % 2} {7.0 / 2}");
```
```text
3 1 3.5
```

A smaller type fits into a larger one by itself. Where something could be lost, and between whole numbers and those with a fraction, you have to write a `cast`:

```tempra
int32 small = 7;
int64 large = small;
float64 half = cast<float64>(small) / 2;
int32 whole = cast<int32>(half);
console.printLine("{large} {half} {whole}");
```
```text
7 3.5 3
```

If you forget it, the compiler does not guess:

```tempra
int64 large = 7;
int32 small = large; // Error: Expected 'int32', found 'int64'.
```

A `cast` checks the number. `cast<int8>(300)` would stop the program, because an `int8` ends at 127.

### Comparing

`==`, `!=`, `<`, `<=`, `>` and `>=` give a `bool`. `&&` means *and*, `||` means *or*, and `!` means *not*:

```tempra
val age = 36;
val isAdult = age >= 18;
console.printLine("{isAdult && age < 65} {!isAdult}");
```
```text
true false
```

> **C++:** Variables are constant unless you write `var`, which is the opposite of C++ with its `const`. Every variable has a value before it is read, and the compiler checks that. Numbers never lose anything silently, and comparing an `int32` with a `uint32` is an error and not a trap. If a number gets too large, a debug build stops at that line, where C++ has undefined behavior. There is no `++`; write `count += 1`.

## Text

Text stands in double quotes. Braces put values into it, and there can be any calculation in them:

```tempra
val apples = 3;
val price = 40;
console.printLine("{apples} apples cost {apples * price} cents.");
```
```text
3 apples cost 120 cents.
```

A `:` in the braces says how the value should look:

```tempra
val price = 2.5;
console.printLine("[{price:.2}] [{42:6}] [{"left":<8}] [{7:03}] [{255:x}]");
```
```text
[2.50] [    42] [left    ] [007] [ff]
```

A `=` in front of the closing brace writes the calculation as well. That is handy for looking into a program: `"{apples * price=}"` gives `apples * price = 120`.

`.2` is the number of digits after the point, a plain number is the width, `<` puts something to the left, a `0` in front fills up with zeros, and `x` writes a number in base 16.

To write a brace itself, double it: `{{`. Some characters need a backslash: `\n` begins a new line, `\t` is a tab, `\"` a quote, and `\\` a backslash. A longer text goes between three quotes, and the spaces in front of the last three are removed from all lines:

```tempra
val poem = """
    Roses are "red",
      violets are blue.
    """;
console.printLine(poem);
```
```text
Roses are "red",
  violets are blue.
```

### Two types for text

You will see `string` and `str`. The difference is small, and it matters:

- A `string` has its own letters. It can grow, and it can be kept.
- A `str` only looks at letters that belong to something else.

If a function only reads a text, its parameter is a `str`. Then it takes every kind of text without copying anything:

```tempra
void greet(str name)
{
    console.printLine("Hello, {name}!");
}

void main()
{
    var string friend = "Ada";
    friend.append(" Lovelace");
    greet(friend);
    greet("Bob");
    greet(friend[..3]);
}
```
```text
Hello, Ada Lovelace!
Hello, Bob!
Hello, Ada!
```

`friend[..3]` is the part up to the third position. It is a `str`, because it looks into `friend`. To make a text of its own out of it, write `string(friend[..3])`.

Many functions can be called on a text:

```tempra
val line = "  apples: 3  ";
val clean = line.trim();
console.printLine("{clean.length} {clean.toUpper()} {clean.contains("app")} {clean.replace("3", "4")}");
for (part in clean.split(":"))
{
    console.printLine("[{part.trim()}]");
}
```
```text
9 APPLES: 3 true apples: 4
[apples]
[3]
```

All of them are in [the page about texts](library/core.texts.md).

> **C++:** `string` is like `std::string`, and `str` is like `std::string_view`, but it can never point to a text that is gone. The compiler refuses a program where that could happen. Texts are compared with `==`, are always UTF-8, and `"{name}"` replaces both `<<` and `std::format`.

## Decisions and loops

`if` does something only if a condition is true:

```tempra
val temperature = 31;
if (temperature > 30)
{
    console.printLine("It is hot.");
}
else if (temperature > 15)
{
    console.printLine("It is nice.");
}
else
{
    console.printLine("It is cold.");
}
```
```text
It is hot.
```

The parentheses and the braces are always there, also around a single line.

`in` asks whether a value lies in a range. `..` leaves out the end, and `..=` takes it in:

```tempra
val letter = 'q';
if (letter in 'a'..='z' && !(letter in 'a'..='e'))
{
    console.printLine("a small letter behind e");
}
```
```text
a small letter behind e
```

`if` can also choose one of two values. Then it always has an `else`:

```tempra
val count = 1;
val word = if (count == 1) "apple" else "apples";
console.printLine("{count} {word}");
```
```text
1 apple
```

### Loops

`while` repeats something as long as a condition is true:

```tempra
var number = 100;
while (number > 1)
{
    number /= 3;
    console.print("{number} ");
}
```
```text
33 11 3 1 
```

`for` goes through something. That can be numbers. `0..5` leaves out the 5, and `1..=5` has it in:

```tempra
for (i in 0..5)
{
    console.print("{i} ");
}
for (i in 1..=5)
{
    console.print("{i} ");
}
```
```text
0 1 2 3 4 1 2 3 4 5 
```

`by` takes larger steps, and `reversed` goes from the end to the start:

```tempra
for (i in 0..10 by 3)
{
    console.print("{i} ");
}
for (i in 0..10 by 3 reversed)
{
    console.print("{i} ");
}
```
```text
0 3 6 9 9 6 3 0 
```

The smaller number always comes first, also when the loop goes backwards.

Or it can be everything in a list. With two names, you get the position as well, which starts with 0:

```tempra
val colors = ["red", "green", "blue"];
for (color in colors)
{
    console.print("{color} ");
}
for (i, color in colors)
{
    console.print("{i}={color} ");
}
```
```text
red green blue 0=red 1=green 2=blue 
```

`reversed` works here too: `for (color in colors reversed)`.

`break` leaves a loop, and `continue` goes on with the next round. If there are loops in loops, a name says which one is meant:

```tempra
outer: for (x in 1..10)
{
    for (y in 1..10)
    {
        if (x * y == 42)
        {
            console.printLine("{x} * {y}");
            break outer;
        }
    }
}
```
```text
6 * 7
```

### One of many

`switch` compares a value with several others. Like `if`, it can do something, or give a value:

```tempra
str describe(int32 number)
{
    return switch (number)
    {
        0 => "nothing",
        1 => "one",
        2, 3 => "a few",
        4..=99 => "many",
        else => "too many to count",
    };
}

void main()
{
    for (number in [0, 3, 50, 1000])
    {
        console.printLine(describe(number));
    }
}
```
```text
nothing
a few
many
too many to count
```

Every possible value needs a case, or there has to be an `else`. The compiler checks that nothing is missing. If a case needs more than one step, it gets braces.

> **C++:** Cases do not fall through, so there is no `break` in a `switch`. It works on texts too. `if` as a value replaces `? :`. An assignment is not an expression, so `if (a = b)` cannot happen by accident.

## Functions

A function begins with the type that it gives back, then its name, and then what it takes:

```tempra
float64 areaOf(float64 width, float64 height)
{
    return width * height;
}

void main()
{
    console.printLine("{areaOf(3, 2.5)}");
}
```
```text
7.5
```

`return` ends the function and gives back a value. If the type is not `void`, every way through the function has to end with one, and the compiler checks that.

If the whole function is one value, `=>` is shorter: `float64 areaOf(float64 width, float64 height) => width * height;` does the same as above.

Parameters at the end can have a default, which is used if the call leaves them out:

```tempra
void drawLine(int32 length, str letter = "-")
{
    console.printLine(letter.repeat(cast<usize>(length)));
}

void main()
{
    drawLine(8);
    drawLine(4, "=");
    drawLine(length = 6, letter = "*");
}
```
```text
--------
====
******
```

The last call says what each argument is for. Write the name wherever a bare `6` or `true` would leave a reader guessing.

### Three ways to take something

This is the most important idea in Tempra, and it needs only two short words. A function can do one of three things with a parameter:

| Written | The function | The call |
|---|---|---|
| `void show(string text)` | only reads it | `show(name)` |
| `void improve(var string text)` | may change it | `improve(var name)` |
| `void keep(own string text)` | takes it over | `keep(name)` |

```tempra
void addDot(var string text)
{
    text.append(".");
}

void main()
{
    var sentence = string("It works");
    addDot(var sentence);
    console.printLine(sentence);
}
```
```text
It works.
```

You can see the `var` at the call as well. So when you read `show(name)`, you know that `name` is the same afterwards, without looking at the function.

Reading never copies anything, no matter how large the value is. What `own` is for comes in [its own chapter](#who-owns-what).

### Functions that look like methods

If the first parameter has `this` in front, the function can be called on a value:

```tempra
bool isEven(this int32 number)
{
    return number % 2 == 0;
}

void main()
{
    val age = 36;
    console.printLine("{age.isEven()}");
}
```
```text
true
```

Several functions can have the same name if their parameters are different. The call decides which one is meant.

> **C++:** A parameter without a word is like `const T&`, or a copy where that is faster. `var` is like `T&`, but visible at the call. `own` is like a `T` that you pass with `std::move`, only that the compiler makes sure that nobody uses the old variable afterwards.

## Lists, maps and sets

A `List` holds any number of values of one type. The type stands between `<` and `>`:

```tempra
var List<int32> numbers = [5, 1, 4];
numbers.add(9);
numbers.sort();
console.printLine("{numbers.length} numbers, the first one is {numbers[0]}");
for (number in numbers)
{
    console.print("{number} ");
}
```
```text
4 numbers, the first one is 1
1 4 5 9 
```

Positions start with 0. If you ask for one that is not there, the program stops with a message that says where. It never reads something else by accident. If you are not sure, `at` gives null instead, and [a later chapter](#when-there-may-be-nothing) shows what to do with that.

To change the values in a loop, write `var` in front of the name:

```tempra
var List<int32> prices = [10, 20];
for (var price in prices)
{
    price += 1;
}
console.printLine("{prices[0]} {prices[1]} {prices.sum()}");
```
```text
11 21 32
```

A `Map` finds values by a key:

```tempra
var ages = Map<string, int32>();
ages.set("Ada", 36);
ages.set("Bob", 7);
*ages.getOrAdd("Ada", 0) += 1;
for (name, age in ages)
{
    console.printLine("{name} is {age}.");
}
console.printLine("{ages.contains("Cleo")}");
```
```text
Ada is 37.
Bob is 7.
false
```

A `Set` holds each value only once:

```tempra
var words = Set<string>();
for (word in "the cat and the dog".words())
{
    words.add(string(word));
}
console.printLine("{words.length} different words");
```
```text
4 different words
```

If you know the values already, write them down. A map has a `:` between each key and its value:

```tempra
Map<string, int32> prices = ["tea": 3, "cake": 5];
Set<int32> primes = [2, 3, 5, 7];
console.printLine("{prices.length} {primes.contains(4)}");
```
```text
2 false
```

If the number of values is fixed, an array needs no memory of its own. `[3]int32` is an array of three numbers:

```tempra
[3]int32 position = [1, 0, 5];
var [100]uint8 buffer = [0; 100];
buffer[0] = 255;
console.printLine("{position.length} {buffer.length} {buffer[0]}");
```
```text
3 100 255
```

A function that only reads a row of values takes a *slice*, `[]int32`. That fits for lists, arrays, and parts of them:

```tempra
int32 total([]int32 numbers)
{
    var sum = 0;
    for (number in numbers)
    {
        sum += number;
    }
    return sum;
}

void main()
{
    List<int32> list = [1, 2, 3, 4];
    console.printLine("{total(list)} {total(list[1..3])} {total([10, 20])}");
}
```
```text
10 5 30
```

> **C++:** `List` is like `std::vector`, `Map` like `std::unordered_map` but with a fixed order, `[3]int32` like `std::array`, and `[]int32` like `std::span<const int32_t>`. Indexes are always checked. Adding to a list while a loop goes over it, or while a pointer leads into it, is an error at compile time.

## Structs

A struct puts values together that belong together:

```tempra
struct Point
{
    int32 x;
    int32 y = 0;
}

void main()
{
    val start = Point { x = 3 };
    var end = Point { x = 5, y = 7 };
    end.y += 1;
    console.printLine("{start.x} {start.y} {end.y}");
}
```
```text
3 0 8
```

Every field that has no default must get a value. The compiler tells you if you forget one.

Three things save some typing. If a variable is called like the field, its name is enough. `val (x, y) = ...` puts the fields into variables, and `for ((x, y) in points)` does that for each item of a list. And `Point { x = 1, ..other }` takes all other fields from another value. With `: Formattable`, a struct can also stand in a text:

```tempra
struct Point : Formattable
{
    int32 x;
    int32 y;
}

Point mirror(Point point)
{
    val (x, y) = point;
    return Point { x = y, y = x };
}

void main()
{
    val x = 3;
    val y = 8;
    console.printLine("{mirror(Point { x, y })}");
}
```
```text
Point { x = 8, y = 3 }
```

If it is clear which type is needed, a dot can take the place of its name. `.{ ... }` is for fields and `.( ... )` for a [constructor](#constructors):

```tempra
struct Point : Formattable
{
    int32 x;
    int32 y;
}

void main()
{
    List<Point> path = [.{ x = 0, y = 0 }, .{ x = 5, y = 3 }];
    console.printLine("{path[1]}");
}
```
```text
Point { x = 5, y = 3 }
```

Both ways mean the same. Write the name where it helps the reader.

### Methods

Functions in a struct belong to it. They use the fields by their names:

```tempra
struct Counter
{
    int32 count = 0;

    int32 doubled()
    {
        return count * 2;
    }

    void increase(int32 by) var
    {
        count += by;
    }
}

void main()
{
    var counter = Counter {};
    counter.increase(5);
    console.printLine("{counter.count} {counter.doubled()}");
}
```
```text
5 10
```

`increase` has `var` behind its parentheses, because it changes the struct. Without that word, a method can only read. It is the same word with the same meaning as for parameters, and a method with `var` can only be called on a variable that is `var` as well.

### Constructors

If a value needs some work at the start, give it a constructor. It is called `this`:

```tempra
struct Account
{
    string owner;
    int64 cents;

    public this(str owner, int64 euros)
    {
        this.owner = string(owner);
        cents = euros * 100;
    }

    /// A value that is calculated each time.
    public float64 euros => cast<float64>(cents) / 100;

    ~this()
    {
        console.printLine("The account of {owner} is closed.");
    }
}

void main()
{
    val account = Account("Ada", 25);
    console.printLine("{account.euros}");
}
```
```text
25.0
The account of Ada is closed.
```

- The constructor has to set every field. `this.owner` is the field, where a parameter has the same name.
- `euros` is a computed value. It reads like a field, but nobody can set it.
- `~this()` is the destructor. It runs by itself when the value ends, which is at the closing brace of the block that it is in. Files, windows and connections close themselves that way, so you cannot forget it.

### Operators

A type can say what `+` or `==` mean for it:

```tempra
struct Vector
{
    float64 x;
    float64 y;

    public Vector operator +(Vector other)
    {
        return Vector { x = x + other.x, y = y + other.y };
    }
}

void main()
{
    val sum = Vector { x = 1, y = 2 } + Vector { x = 0.5, y = 0 };
    console.printLine("{sum.x} {sum.y} {sum == Vector { x = 1.5, y = 2 }}");
}
```
```text
1.5 2.0 true
```

`==` is there without writing anything, as long as all fields have it. For `<` and its friends there is one operator, `<=>`, and the [reference](reference.md#operators-of-types) shows how.

### Who can use it

Without a word in front, only the same file can use a name. `internal` opens it for the whole project, and `public` for everybody:

```tempra
public struct Thermometer
{
    float64 celsius = 0; // Only this file can touch it.

    public float64 fahrenheit => celsius * 1.8 + 32;

    public void set(float64 value) var
    {
        celsius = value;
    }
}
```

If many names in a row are for everybody, write the word once and put them in braces:

```tempra
public struct Weather
{
    public
    {
        float64 temperature = 20;
        float64 wind = 0;
        bool isRaining = false;

        bool isNice() { return temperature > 18 && wind < 5 && !isRaining; }
    }

    int32 timesRead = 0; // Still only for this file.
}
```

> **C++:** There are no copy constructors, move constructors or assignment operators to write. A struct of plain numbers is copied, and everything else moves; `clone()` copies a text and `toList()` a list where you want that, and a struct gets a method for it if it needs one. A destructor never runs twice for the same value. A constructor can fail, as [the chapter about errors](#when-something-goes-wrong) shows. A `struct` has no base class and no virtual functions; a [class](#classes) has.

## Enums

An enum is a type with a few possible values:

```tempra
enum Direction
{
    Left,
    Right,
}

void main()
{
    val way = Direction.Left;
    console.printLine("{way} {way == .Right}");
}
```
```text
Left false
```

If the type is known already, the name of the enum can be left out. The dot stays: `.Right`.

The cases of an enum can carry values, and each case can have different ones. That is one of the most useful things in the language, because it describes exactly what is possible:

```tempra
enum Shape
{
    Circle(float64 radius),
    Rectangle(float64 width, float64 height),
    Point,
}

float64 areaOf(Shape shape)
{
    return switch (shape)
    {
        .Circle(radius) => 3.14159 * radius * radius,
        .Rectangle(width, height) => width * height,
        .Point => 0,
    };
}

void main()
{
    for (shape in [Shape.Circle(1), .Rectangle(2, 3), .Point])
    {
        console.printLine("{areaOf(shape):.2}");
    }
}
```
```text
3.14
6.00
0.00
```

`switch` finds out which case it is, and gives names to the values in it. There is no way to ask a rectangle for its radius. If you add a `Triangle` later, the compiler shows you every `switch` that does not know it yet.

If only one case is interesting, an `if` with `is` is shorter:

```tempra
enum Shape
{
    Circle(float64 radius),
    Point,
}

void show(Shape shape)
{
    if (shape is .Circle(radius))
    {
        console.printLine("round, {radius} from the middle");
    }
}
```

If nothing else is of use to the rest of the function, `val ... else` leaves with all others, and needs no braces around the rest:

```tempra
enum Shape
{
    Circle(float64 radius),
    Box(int32 width, int32 height),
    Point,
}

void roll(Shape shape)
{
    val .Circle(radius) = shape else return;
    console.printLine("It rolls {radius * 6.28:.1} with each turn.");
}

str nameOf(Shape shape)
{
    return switch (shape)
    {
        .Box(width, height) if (width == height) => "square",
        .Box => "box",
        .Circle => "circle",
        .Point => "point",
    };
}

void main()
{
    roll(.Point);
    roll(.Circle(2));
    console.printLine(nameOf(.Box(width = 3, height = 3)));
}
```
```text
It rolls 12.6 with each turn.
square
```

The first case of the `switch` has a condition. It only counts if the condition is true, and otherwise the next cases get their turn.

> **C++:** This replaces `enum class`, `union` with a tag, and `std::variant` with `std::visit`.

## When there may be nothing

Sometimes there is no answer. Which place does "Zoe" have in a list where she is not? For that, a type can have a `?` in front. A `?int32` is a number, or `null`:

```tempra
?usize placeOf(str wanted, []str names)
{
    for (i, name in names)
    {
        if (name == wanted)
        {
            return i;
        }
    }
    return null;
}

void main()
{
    val names = ["Ada", "Bob"];
    val place = placeOf("Bob", names);
    if (place != null)
    {
        console.printLine("Bob is number {place + 1}.");
    }
    console.printLine("{placeOf("Zoe", names) == null}");
}
```
```text
Bob is number 2.
true
```

You cannot use such a value until you have checked it. After `if (place != null)`, the compiler knows that it is there, and `place` is an ordinary number:

```tempra
?int32 maybe = null;
val next = maybe + 1; // Error: '+' does not work on '?int32'.
```

To check a value and give it a name in one step, put `val` into the condition:

```tempra
List<int32> numbers = [4, 8, 15];
if (val last = numbers.last())
{
    console.printLine("The last one is {*last}.");
}
```
```text
The last one is 15.
```

`while (val line = lines.next())` goes on in the same way until there is nothing more.

`??` is a short way to say what happens if there is nothing. That can be another value, or leaving the function:

```tempra
void showFirst(List<string> names)
{
    val first = names.first() ?? return;
    console.printLine("{*first}");
}

void main()
{
    ?int32 width = null;
    console.printLine("{width ?? 800}");
    showFirst(["Ada", "Bob"]);
    showFirst([]);
}
```
```text
800
Ada
```

`first()` gives a pointer to the item, and `*first` is the item itself. More about that [below](#pointers-and-memory).

> **C++:** `?T` is like `std::optional<T>`, and for pointers it is the difference between one that may be null and one that never is. A pointer without a `?` is always there, so nobody has to check it, and a check that is missing is an error at compile time and not a crash.

## When something goes wrong

A file can be missing, and what somebody types may be no number. A function that can fail says so in its type: `NumberError!int32` is either an `int32`, or a `NumberError`.

```tempra
enum AgeError
{
    NotANumber,
    TooOld(int32 age),
}

AgeError!int32 readAge(str text)
{
    val age = text.parse<int32>() catch (_) fail .NotANumber;
    if (age > 150)
    {
        fail .TooOld(age);
    }
    return age;
}

void main()
{
    for (text in ["36", "abc", "999"])
    {
        val age = readAge(text) catch (error)
        {
            switch (error)
            {
                .NotANumber => console.printLine("'{text}' is no number."),
                .TooOld(age) => console.printLine("Nobody is {age} years old."),
            }
            continue;
        };
        console.printLine("{age} is fine.");
    }
}
```
```text
36 is fine.
'abc' is no number.
Nobody is 999 years old.
```

Three words are all there is to it:

- `fail` leaves the function with an error.
- `catch` says what to do if a call failed. That can be another value, as in `catch (_) 0`, a way out, as in `catch (_) return`, or a block.
- `try` passes the error on to whoever called this function.

`try` is the one you will use most. It gives you the value if all went well, and otherwise leaves the function with the same error:

```tempra
import std.console;
import std.files;

files.FileError!usize countLines(str path)
{
    val text = try files.readText(path);
    var usize count = 0;
    for (_ in text.lines())
    {
        count += 1;
    }
    return count;
}

!void main()
{
    try files.writeText("poem.txt", "one\ntwo\nthree\n");
    console.printLine("{try countLines("poem.txt")} lines");
    try files.delete("poem.txt");
}
```
```text
3 lines
```

`!void` without a name in front means *any error*. If `main` ends with one, the program prints it and ends with the code 1.

You cannot forget an error, because ignoring one does not compile:

```tempra
import std.files;

void main()
{
    files.delete("old.txt"); // Error: This call can fail, but its error is not handled.
}
```

### Cleaning up

`defer` runs something at the end of the block, however the block is left. `errdefer` does so only if the function fails:

```tempra
void main()
{
    console.printLine("open");
    defer console.printLine("close");
    console.printLine("work");
}
```
```text
open
work
close
```

You rarely need it, because a destructor does the same for a type. It helps with things that have none, such as those from C.

### Mistakes in the program

Some problems are nobody's input but a mistake in the code: a position outside of a list, or a division by zero. For those the program stops at once, with a message and the line. You can do that yourself with `panic("the list is never empty here")`.

> **C++:** There are no exceptions. An error is an ordinary value that is returned, so you can see in every function where it may end early, and it costs no more than an `if`. A constructor can fail as well: `FileError!this(str path)`.

## Who owns what

Every program needs memory, and memory has to be given back. In some languages you do that yourself, and forget it. Others have a garbage collector that stops the program now and then to clean up. Tempra does neither. It has three rules, and the compiler makes sure that everybody follows them:

1. Every value has one owner. When the owner ends, the value ends.
2. Others can borrow the value: either many who read it, or one who changes it.
3. Nothing borrowed can live longer than its owner.

### Moving

If you give a value to another variable, it has a new owner. It *moves*:

```tempra
val first = string("Ada");
val second = first;
console.printLine(second);
console.printLine(first); // Error: 'first' was moved.
```

There was only ever one text, and now `second` has it. If you want two, say so:

```tempra
val first = string("Ada");
val second = first.clone();
console.printLine("{first} {second}");
```
```text
Ada Ada
```

Small values such as numbers, and structs that have only those, are simply copied. You do not have to think about it, because the compiler tells you when it matters.

A function takes something over with `own`. That is right if it wants to keep it:

```tempra
struct Library
{
    List<string> books = [];

    void add(own string title) var
    {
        books.add(title);
    }
}

void main()
{
    var library = Library {};
    val title = string("Dune");
    library.add(title);
    library.add("Emma");
    console.printLine(library.books.join(", "));
}
```
```text
Dune, Emma
```

After `library.add(title)`, the library owns the text, and `title` cannot be used any more. Nothing was copied.

### Borrowing

Most functions only look at something for a moment. Then they borrow it, which is what a parameter without a word does. You have used that all the time.

The second rule says that nobody may change a value while somebody else looks at it. It prevents a mistake that is hard to find in other languages:

```tempra
var List<string> names = ["Ada", "Bob"];
val first = &names[0];
names.add("Cleo"); // Error: 'names' cannot be changed here, because it is borrowed.
console.printLine("{*first}");
```

`&names[0]` is a pointer to the first item. Adding a name can move all items to another place in memory, and then the pointer would lead nowhere. If the pointer is not used after the `add`, everything is fine, and the compiler accepts it:

```tempra
var List<string> names = ["Ada", "Bob"];
val first = &names[0];
console.printLine("{*first}");
names.add("Cleo");
console.printLine("{names.length}");
```
```text
Ada
3
```

The third rule is about the end of things:

```tempra
str firstWord()
{
    val text = string("one two");
    return text[..3]; // Error: The result would point to 'text', which ends with the function.
}
```

`text` ends with the function, and the result would look at letters that are gone. Return a `string` instead, which owns what it has:

```tempra
string firstWord()
{
    val text = string("one two");
    return string(text[..3]);
}
```

### If the compiler refuses

These errors are new to most people. Nearly all of them go away in one of these ways:

| The message says | What helps |
|---|---|
| it was moved | Use it before that line, or pass on a copy: `clone()` for a text, `toList()` for a list of simple values |
| it is borrowed from the caller and cannot be moved | Take the parameter with `own`, or copy it |
| it cannot be changed or used, because it is borrowed | Finish what you do with the pointer first, and then make the change |
| the result would point to something that ends | Return a value of its own, such as `string(...)` |

> **C++:** These are the rules that good C++ follows anyway: `std::unique_ptr` for owners, references for everybody else, and no reference that outlives its target. The difference is that they are checked. A move leaves nothing behind that you could use by mistake, and there is no `std::move` to write.

## Pointers and memory

A pointer says where a value is. `&value` makes one, and `*pointer` is the value that it leads to. For fields and methods, the `*` is not needed:

```tempra
struct Player
{
    string name;
    int32 score = 0;
}

*Player better(Player a, Player b) from a, b
{
    return if (a.score >= b.score) &a else &b;
}

void main()
{
    val ada = Player { name = "Ada", score = 12 };
    val bob = Player { name = "Bob", score = 7 };
    val winner = better(ada, bob);
    console.printLine("{winner.name} wins.");
}
```
```text
Ada wins.
```

`from a, b` tells callers what the result can point to. It is only needed if there is more than one possibility.

| Type | What it is |
|---|---|
| `*Player` | A pointer that can read |
| `*var Player` | A pointer that can change what it leads to. It is made with `&var player` |
| `own *Player` | A pointer that owns the player. It is made with `new` |
| `?*Player` | Any of them can have a `?`. Then it may be null |

### Memory of its own

`new` puts a value into memory of its own, on the *heap*, and gives you the pointer that owns it. When the pointer ends, the value ends, and the memory is free again. There is no `delete`.

One use for this is a value that has others of its own type in it, such as a tree:

```tempra
struct Node
{
    int32 value;
    ?own *Node left = null;
    ?own *Node right = null;

    void add(int32 newValue) var
    {
        if (newValue < value)
        {
            if (left != null)
            {
                left.add(newValue);
            }
            else
            {
                left = new Node { value = newValue };
            }
        }
        else if (right != null)
        {
            right.add(newValue);
        }
        else
        {
            right = new Node { value = newValue };
        }
    }

    void print()
    {
        if (left != null)
        {
            left.print();
        }
        console.print("{value} ");
        if (right != null)
        {
            right.print();
        }
    }
}

void main()
{
    var tree = Node { value = 5 };
    for (value in [8, 1, 6, 3])
    {
        tree.add(value);
    }
    tree.print();
}
```
```text
1 3 5 6 8 
```

When `tree` ends, all of its nodes end with it.

> **C++:** `own *T` is `std::unique_ptr<T>`, as small and as fast. `*T` is `const T*` that is never null and never dangles, and `*var T` is a `T*` with the same promises. There is no arithmetic with them. For that there are `raw` pointers, which need `unsafe`, as [in the chapter about C](#using-c-and-c).

## Classes

A `class` is for objects that have an identity: a window, a player, a connection. Its objects are always made with `new`, and stay in one place. One class can build on another:

```tempra
open class Animal
{
    protected string name;

    public this(str name)
    {
        this.name = string(name);
    }

    public virtual str sound()
    {
        return "...";
    }

    public void speak()
    {
        console.printLine("{name} says {sound()}");
    }
}

class Dog : Animal
{
    public this(str name) : base(name)
    {
    }

    public override str sound()
    {
        return "woof";
    }
}

void main()
{
    List<own *Animal> animals = [new Animal("Blob"), new Dog("Rex")];
    for (animal in animals)
    {
        animal.speak();
    }
}
```
```text
Blob says ...
Rex says woof
```

- Only an `open class` can be the base of another class.
- `virtual` lets other classes replace a method, and `override` does it.
- `base(name)` calls the constructor of the base class.
- `protected` means that only this class and those built on it can use a name.
- An `abstract class` has no objects itself, and its `abstract` methods have no body.

When in doubt, use a `struct`. Most types are values, and an [enum](#enums) or an [interface](#interfaces) is often a better answer than a base class.

> **C++:** There is one base class and no multiple inheritance. Destructors are virtual without a word, and an object cannot be cut to its base by a copy. `override` is not optional.

## Interfaces

An interface lists methods that a type must have. Different types can have the same one, and code can work with all of them:

```tempra
interface Shape
{
    float64 area();

    void describe()
    {
        console.printLine("An area of {area():.1}");
    }
}

struct Square : Shape
{
    float64 side;

    public float64 area()
    {
        return side * side;
    }
}

struct Circle : Shape
{
    float64 radius;

    public float64 area()
    {
        return 3.14159 * radius * radius;
    }
}

void main()
{
    List<own *Shape> shapes = [new Square { side = 2 }, new Circle { radius = 1 }];
    for (shape in shapes)
    {
        shape.describe();
    }
}
```
```text
An area of 4.0
An area of 3.1
```

A method with a body in the interface is a default. A type that has none of its own gets it.

The standard library has several interfaces that make your types fit in. With `Formattable`, a value can stand in a text. A struct is written with its fields, unless you say how it should look:

```tempra
struct Money : Formattable
{
    int64 cents;

    public void format(*var TextWriter writer, FormatOptions options)
    {
        writer.write("{cents / 100}.{cents % 100:02} €");
    }
}

void main()
{
    console.printLine("That is {Money { cents = 1205 }}.");
}
```
```text
That is 12.05 €.
```

> **C++:** An interface is like a class with only virtual methods. A struct with one stays as small as it was, because the table of methods belongs to the pointer and not to the object. In [generic code](#generic-code), an interface works like a concept, and then costs nothing.

## Functions as values

A function can be given to another one. Short functions are written right where they are needed:

```tempra
var List<string> names = ["Cleo", "Ada", "Bob"];
names.sortBy((a, b) => a.length < b.length);
console.printLine(names.join(" "));
usize limit = 3;
console.printLine("{names.any((name) => name.length > limit)}");
```
```text
Ada Bob Cleo
true
```

`(a, b) => a.length < b.length` is a function with two parameters. It can use the variables around it, such as `limit`. If it does more than calculate one value, it gets braces.

The type of a function looks like the function without its names:

```tempra
void repeat(int32 times, void(int32) action)
{
    for (i in 0..times)
    {
        action(i);
    }
}

void main()
{
    var sum = 0;
    repeat(4, (i) =>
    {
        sum += i;
    });
    console.printLine("{sum}");
}
```
```text
6
```

A short function borrows what it uses. To keep one for later, it must own that, and `own` in front of it does so:

```tempra
struct Button
{
    string label;
    own void() onClick;
}

void main()
{
    val message = string("Saved!");
    val button = Button { label = "Save", onClick = own () => console.printLine(message) };
    button.onClick();
}
```
```text
Saved!
```

> **C++:** `(x) => x + 1` is a lambda that captures by reference, but it cannot outlive what it captured. `own (x) => x + 1` captures by moving, and can be kept, as in a `std::function`.

## Generic code

A function or a type can work for many types. A name in `<` and `>` stands for the type:

```tempra
struct Pair<A, B>
{
    A first;
    B second;
}

T largest<T : Ordered + Copyable>([]T items, T start)
{
    var best = start;
    for (item in items)
    {
        if (item > best)
        {
            best = item;
        }
    }
    return best;
}

void main()
{
    val pair = Pair<string, int32> { first = "Ada", second = 36 };
    console.printLine("{pair.first} {pair.second}");
    console.printLine("{largest([3, 9, 4], 0)} {largest([0.5, 0.25], 0)}");
}
```
```text
Ada 36
9 0.5
```

`T : Ordered + Copyable` says what `T` has to be able to do. Without `Ordered`, the `>` would be an error, because not every type has an order. At the call, the compiler finds out by itself what `T` is.

> **C++:** These are templates, and just as fast, because each type gets its own code. But they are checked where they are written, against what `T` promises. A mistake shows up as one line in the template, and not as a page of errors in the code that uses it.

## Projects, modules and tests

### Several files

Each file is a module, and its name is the name of the file. If `shapes.tempra` has this in it:

<!-- not checked -->
```tempra
public float64 areaOfCircle(float64 radius)
{
    return 3.14159 * radius * radius;
}
```

then `main.tempra` next to it can use what is `public` or `internal` there:

<!-- not checked -->
```tempra
import shapes;
import std.console;

void main()
{
    console.printLine("{shapes.areaOfCircle(2)}");
}
```

A file `drawing/colors.tempra` in a folder is imported with `import drawing.colors;`, and then used as `colors`. `import drawing.colors { mix };` makes only `mix` known, which then needs no `colors.` in front. Two modules may import each other.

### A project

For more than a few files, let Tempra make a project:

```
tempra new stock
```

That gives you a folder with `project.tempra`, which describes the project, and `source/main.tempra`, where it starts. In this folder, the commands need no file names: `tempra run`, `tempra build` and `tempra test`.

The project file is ordinary Tempra:

```tempra
Project project = Project
{
    name = "stock",
    version = "1.0.0",
    outputs = [Output { name = "stock" }, Output { name = "stockTool", source = "source/tool.tempra" }],
};
```

[The page about projects](library/std.projects.md) lists everything that can stand there.

### Packages

A package is a library that your project uses. `tempra add` copies one into the folder `libraries` and lists it in `project.tempra`:

```
tempra add sdl                                      One from TempraPackages
tempra add https://github.com/somebody/lines        A Git repository
tempra add ../shapes                                A project on this computer
```

That is all: your code can import it now, and so can the editor. If the package needs others, it brings them along. `tempra update` fetches newer versions, and `tempra remove sdl` takes one away. Nothing is ever downloaded while you build, so a project that built yesterday builds today.

The packages in TempraPackages are compiled already, so the first build with one is as fast as the next. `tempra add sdl --sources` gets the source files, and compiles them with your program. That is for programs that leave parts of a library out, or change it.

A library is made in the same way as a program. `tempra new --library shapes` begins one, and `kind = .StaticLibrary` in its `Output` makes a file that programs in C and C++ can use too. What the library needs is inside that file, so whoever uses it does not have to know about it.

### Tests

A test is a block with a name. It can stand next to the code that it tests:

```tempra
int32 doubled(int32 number)
{
    return number * 2;
}

test "doubling"
{
    expect(doubled(4) == 8);
    expect(doubled(-1) == -2);
}
```

`tempra test` runs all of them. If a comparison is wrong, it shows both sides. Tests are not part of the finished program.

> **C++:** There is no CMake. The project file cannot start programs or reach the network, so opening somebody's project is safe.

## A whole program

Here is a small program that keeps a list of things to do in a file. It uses most of what you have read so far. If you want to practice, make a project and type it in.

```tempra
import std.console;
import std.files;
import std.json;

struct Task
{
    public string title;
    public bool isDone = false;
}

struct TaskList
{
    public List<Task> tasks = [];

    void add(str title) var
    {
        tasks.add(Task { title = string(title) });
    }

    /// Marks a task as done. The first one has the number 1.
    bool finish(usize number) var
    {
        if (number == 0 || number > tasks.length)
        {
            return false;
        }
        tasks[number - 1].isDone = true;
        return true;
    }

    void show()
    {
        for (i, task in tasks)
        {
            val mark = if (task.isDone) "x" else " ";
            console.printLine("{i + 1}. [{mark}] {task.title}");
        }
    }
}

/// The list in a file. It is empty if there is no file yet.
!TaskList load(str path)
{
    if (!files.exists(path))
    {
        return TaskList {};
    }
    val text = try files.readText(path);
    return try json.read<TaskList>(text);
}

!void main([]string arguments)
{
    val path = "tasks.json";
    var list = try load(path);
    val command = if (arguments.length > 0) arguments[0].view() else "show";
    switch (command)
    {
        "add" =>
        {
            list.add(arguments[1..].join(" "));
        }
        "done" =>
        {
            val number = if (arguments.length > 1) arguments[1].parse<usize>() catch (_) 0 else 0;
            if (!list.finish(number))
            {
                console.printErrorLine("There is no such task.");
                return;
            }
        }
        "show" => list.show(),
        else => console.printErrorLine("Use add, done or show."),
    }
    try files.writeText(path, json.write(list, 2));
}
```

```
tempra build -O2 tasks.tempra
./tasks add Buy milk
./tasks add Learn Tempra
./tasks done 1
./tasks show
```
```text
1. [x] Buy milk
2. [ ] Learn Tempra
```

Look at `load`: it can fail in two different ways, and `!TaskList` covers both. `json.read` fills the struct from the text, without any code for that.

## Doing several things at once

A computer can do several things at the same time, each in a *thread*. The simplest way to use that is to let it divide the work:

```tempra
import std.console;
import std.threads;

int64 slowSquare(int64 number)
{
    return number * number;
}

!void main()
{
    var List<int64> numbers = [1, 2, 3, 4];
    threads.changeEach(var numbers, (number) => { number = slowSquare(number); });
    console.printLine("{numbers.sum()}");

    val task = try threads.compute(own () => slowSquare(12));
    console.printLine("This goes on in the meantime.");
    console.printLine("{task.result()}");
}
```
```text
30
This goes on in the meantime.
144
```

`compute` starts a thread that works on one value, and `result()` waits for it.

The hard part about threads is that two of them can change the same thing at the same time, and then the result depends on luck. In Tempra that does not compile:

```tempra
import std.threads;

void main()
{
    var total = 0;
    threads.forEachIndex(100, (index) => { total += 1; }); // Error: Several threads run this function at once, but it changes 'total'.
}
```

A `Locked` value lets only one thread in at a time:

```tempra
import std.console;
import std.threads;

void main()
{
    val total = threads.Locked<int32>(0);
    threads.forEachIndex(100, (index) =>
    {
        total.use((sum) => { sum += 1; });
    });
    console.printLine("{total.copy()}");
}
```
```text
100
```

For a single number, an [`Atomic`](library/std.atomics.md) is faster. A [`Queue`](library/std.threads.md#queue) brings values from one thread to another.

> **C++:** A data race is an error at compile time, and not undefined behavior. A mutex belongs to the value that it protects, so nobody can use the value without the lock.

## Code that runs while compiling

Any function can run while the program is compiled, if it does nothing with the outside world. `comptime` asks for that, and the finished program contains only the result:

```tempra
int32 sumTo(int32 limit)
{
    var sum = 0;
    for (i in 1..=limit)
    {
        sum += i;
    }
    return sum;
}

void main()
{
    comptime val total = sumTo(100);
    console.printLine("{total}");
}
```
```text
5050
```

Code can also look at types. This prints the fields of any struct, and it is how `json.write` works:

```tempra
struct Player
{
    string name;
    int32 score;
}

void showFields<T>()
{
    comptime for (field in typeInfo<T>().fields)
    {
        console.printLine("{field.name} is a {field.typeName}");
    }
}

void main()
{
    showFields<Player>();
}
```
```text
name is a string
score is a int32
```

And `comptime if` leaves out code that does not fit the system:

```tempra
void main()
{
    comptime if (target.system == .Windows)
    {
        console.printLine("Hello, Windows!");
    }
    else
    {
        console.printLine("Hello, everybody else!");
    }
}
```

> **C++:** This replaces the preprocessor, most uses of template tricks, and `constexpr`. There is no second language to learn: loops, lists and errors work as always.

## Using C and C++

A header of C can be imported like a module. The compiler reads it, and the editor completes its names:

```tempra
import c "stdlib.h" as c;
import std.console;

void main()
{
    val number = unsafe c.abs(-5);
    console.printLine("{number}");
}
```
```text
5
```

`unsafe` means that you vouch for the call, because the compiler cannot see what C does. If you trust the whole header, say it once: `unsafe import c "stdlib.h" as c;`. Your own C and C++ files can be part of the project, and are compiled along with it.

C++ works too, with classes, overloads and templates:

<!-- not checked -->
```tempra
import cpp "vector" as cpp;
import std.console;

void main()
{
    var numbers = new cpp.std.vector<int32>();
    numbers.push_back(3);
    numbers.push_back(4);
    for (number in numbers)
    {
        console.print("{number} ");
    }
}
```

A project does not need any Tempra at all. `tempra new --cpp stock` makes one in C++, and `--c` one in C, which `tempra build`, `tempra run` and `tempra debug` treat like all others. [The reference](reference.md#projects-in-c-and-c) says more about them.

Keep `unsafe` in a few small functions, with a safe one around them. The rest of the program then never needs the word. The [reference](reference.md#unsafe-code) says exactly what it allows.

## Programs for the web

The same program can run in a browser. The compiler makes WebAssembly out of it, with a page around it:

```
tempra build -O2 --strip --target web hello.tempra
```

There are three files then. `hello.html` is the page, `hello.js` starts the program, and `hello.wasm` is the program. What it prints is shown in the page and in the console of the browser. A browser loads them only from a server, and any will do: `python3 -m http.server` in that folder, for example. Without a page, `node hello.js` runs it too.

A program reaches the page through functions that are written in JavaScript. Declare them as if they came from C:

```tempra
import std.atomics;

extern "C"
{
    void setTitle(raw *char8 text, usize length);
    void everySecond(raw void() callback);
}

atomics.Atomic<int32> seconds = atomics.Atomic<int32>(0);

void countOn()
{
    val title = "{seconds.add(1) + 1} seconds";
    unsafe setTitle(title[..].pointer, title.length);
}

void main()
{
    unsafe everySecond(countOn);
}
```

A file of JavaScript that is given to the compiler as well has these functions. It gets the object `web`, which reads the memory of the program and calls back into it:

```js
// page.js
export default (web) => ({
  setTitle(text, length) {
    document.title = web.text(text, length);
  },
  everySecond(callback) {
    web.stayAlive(); // The program goes on after `main`.
    setInterval(() => web.call(callback), 1000);
  },
});
```
```
tempra build --target web clock.tempra page.js
```

`main` has to come to its end, because the browser shows nothing new before that. So a game has no loop that waits: it draws one picture whenever the browser calls, as `countOn` does here. The [reference](reference.md#programs-for-the-web) lists what `web` can do, and what programs for the web cannot do yet.

## From C++ to Tempra

If you know C++, this chapter alone gets you quite far.

### The same thing in both

A class with a resource, an error and a loop, in C++:

```cpp
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

class WordCounter
{
public:
    explicit WordCounter(const std::string& path)
    {
        std::ifstream file(path);
        if (!file)
        {
            throw std::runtime_error("cannot open " + path);
        }
        std::string word;
        while (file >> word)
        {
            ++counts[word];
        }
    }

    int countOf(const std::string& word) const
    {
        const auto found = counts.find(word);
        return found == counts.end() ? 0 : found->second;
    }

private:
    std::map<std::string, int> counts;
};

int main()
{
    try
    {
        const WordCounter counter("poem.txt");
        std::cout << counter.countOf("rose") << '\n';
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
```

And in Tempra:

```tempra
import std.console;
import std.files;

struct WordCounter
{
    Map<string, int32> counts = Map<string, int32>();

    public files.FileError!this(str path)
    {
        val text = try files.readText(path);
        for (word in text.words())
        {
            *counts.getOrAdd(string(word), 0) += 1;
        }
    }

    public int32 countOf(str word)
    {
        return *(counts.get(word) ?? return 0);
    }
}

!void main()
{
    val counter = try WordCounter("poem.txt");
    console.printLine("{counter.countOf("rose")}");
}
```

### Word by word

| C++ | Tempra |
|---|---|
| `const int x = 5;` | `int32 x = 5;` or `val x = 5;` |
| `int x = 5;` | `var int32 x = 5;` or `var x = 5;` |
| `int`, `unsigned`, `long long`, `size_t` | `int32`, `uint32`, `int64`, `usize` |
| `float`, `double` | `float32`, `float64` |
| `int twice(int x) { return 2 * x; }` | `int32 twice(int32 x) => 2 * x;` |
| `if (auto x = find(y))` | `if (val x = find(y))` |
| `auto [x, y] = point;` | `val (x, y) = point;` |
| `x >= 0 && x < n` | `x in 0..n` |
| `static_cast<int>(x)` | `cast<int32>(x)`, which checks the value |
| `static_cast<uint8_t>(x)` to cut off bits | `truncate<uint8>(x)` |
| `x++;` | `x += 1;` |
| `a ? b : c` | `if (a) b else c` |
| `for (int i = 0; i < n; ++i)` | `for (i in 0..n)` |
| `for (int i = 0; i < n; i += 2)` | `for (i in 0..n by 2)` |
| `for (int i = n; i-- > 0;)` | `for (i in 0..n reversed)` |
| `for (const auto& x : list)` | `for (x in list)` |
| `for (auto& x : list)` | `for (var x in list)` |
| `do { } while (x);` | `while (true) { … if (!x) { break; } }` |
| `void f(const T& x)` | `void f(T x)` |
| `void f(T& x)`, called as `f(x)` | `void f(var T x)`, called as `f(var x)` |
| `void f(T x)`, called as `f(std::move(x))` | `void f(own T x)`, called as `f(x)` |
| `int size() const` | `int32 size()` |
| `void clear()` that changes the object | `void clear() var` |
| `const T*` | `*T`, or `?*T` if it can be null |
| `T*` | `*var T`, or `?*var T` |
| `std::unique_ptr<T>`, `std::make_unique<T>(…)` | `own *T`, `new T(…)` |
| `nullptr` | `null` |
| `pointer->field` | `pointer.field` |
| `std::string`, `std::string_view` | `string`, `str` |
| `std::vector<T>` | `List<T>` |
| `std::unordered_map<K, V>` | `Map<K, V>` |
| `std::array<T, 4>`, `std::span<T>` | `[4]T`, `[]var T` |
| `std::optional<T>` | `?T` |
| `std::expected<T, E>`, exceptions | `E!T` with `fail`, `try` and `catch` |
| `std::variant<A, B>` | an `enum` with data |
| `enum class Color { Red };` | `enum Color { Red }` |
| `[&](int x) { return x + n; }` | `(x) => x + n` |
| `[n = std::move(n)](int x) { … }` | `own (x) => …` |
| `template <typename T>` with a concept | `<T : Interface>` |
| `constexpr`, `consteval` | `comptime` |
| `#ifdef _WIN32` | `comptime if (target.system == .Windows)` |
| `#include "shapes.h"` | `import shapes;` |
| `namespace` | each file is one |
| `using Names = std::vector<std::string>;` | `type Names = List<string>;` |
| `friend` | Everything in one file can use everything there |
| `Point(int x, int y) : x(x), y(y) {}` | `this(int32 x, int32 y) { this.x = x; this.y = y; }`, or no constructor and `Point { x = 1, y = 2 }` |
| `~Point()` | `~this()` |
| `std::mutex` with a value next to it | `threads.Locked<T>` |
| `assert(x);` | `if (!x) { panic("…"); }` |
| `std::cout << x << '\n';` | `console.printLine("{x}");` |

### What to watch out for

- **Assigning moves.** `val b = a;` takes a list or a text away from `a`. In C++ it would copy. Write `a.clone()` for that. Your own types get it with `: Cloneable`.
- **The order of the bit operators.** `flags & mask == 0` means `(flags & mask) == 0`, as it reads. In C++ it does not.
- **Types read from left to right.** `?*[]int32` is an optional pointer to a slice of `int32`. The array length stands in front: `[4]int32 row`.
- **Structs can change their layout.** The compiler sorts the fields to save space. If C has to read a struct, make it an `extern struct`.
- **No code before `main`.** Global variables have values that are known while compiling, so the order of their files does not matter.
- **Globals that change** must be safe for threads: an `Atomic`, a `Locked`, or `unsafe` at each use.
- **Results count.** A result that nobody uses is an error. Write `_ = f();` if you mean it.

### What is gone, and what replaces it

| Gone | Because |
|---|---|
| Headers, forward declarations, `#include` guards | A module is one file, in any order |
| Macros | `comptime`, and generic functions |
| Exceptions | Errors are values that nobody can overlook |
| `new` without an owner, `delete` | Owners free what they own |
| Copy and move constructors, the rule of five | Moving is built in, and a copy is always written: `clone()` |
| Implicit conversions | Only those that lose nothing are left |
| Multiple inheritance | Interfaces |
| `goto` | Loops with names, `defer` and `errdefer` |
| Undefined behavior outside of `unsafe` | The compiler refuses it, or the program stops with a message |

### What is new

- The compiler proves that no pointer dangles and that no two threads race.
- An `enum` with data, together with a `switch` that must know every case, also in data inside of data.
- `null` only where a `?` says so.
- Any size for a number: `uint3`, `int44`, `float24`.
- The compiler brings a build system, a formatter, a test runner, a documentation tool and a language server, and builds for Windows, Linux, macOS, Android and the web from any of them.

You now know most of the language. The [reference](reference.md) has the rest, and the [standard library](library/README.md) is worth a look before you write something yourself.
