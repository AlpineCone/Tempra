<p><a href="../README.md"><picture><source media="(prefers-color-scheme: dark)" srcset="logo/logo-dark.svg"><img src="logo/logo.svg" alt="Tempra" height="40"></picture></a></p>

# Tempra reference

This page has every rule of the language, for looking things up. To learn Tempra, start with the [guide](guide.md) or with the [tutorials](tutorials/README.md), which build real programs. What comes with the language is in the [standard library](library/README.md).

Each part begins with the rule. After it come examples, the reasons where they are not obvious, and what people get wrong. If you only need to know how something is written, the first lines are enough.

The examples are compiled whenever Tempra changes, and those with a part *Prints* below them are run as well. A comment `// Error:` marks a line that the compiler refuses, with the message that it gives. Examples without a `main` leave out what is around them: statements stand in a function, and `console` needs an `import std.console;`. The [formal grammar](../tests/grammar/tempra.lark) is the last word about the syntax.

- [Files and names](#files-and-names): [comments](#comments), [names and style](#names-and-style), [keywords](#keywords)
- [Values as text](#literals): [numbers](#numbers), [characters](#characters), [text](#text), [lists](#lists)
- [Types](#types): [numbers](#number-types), [conversions](#conversions), [text types](#text-types), [arrays and slices](#arrays-and-slices), [pointers](#pointers), [optionals](#optionals), [results](#results), [functions](#function-types), [vectors](#vectors)
- [Variables](#variables): [local variables](#local-variables), [global variables](#global-variables)
- [Expressions](#expressions): [operators](#operators), [overflow](#overflow), [`if` as a value](#if-as-a-value), [short functions](#short-functions), [`new`](#new)
- [Statements](#statements): [assignments](#assignments), [`if`](#if), [`while`](#while), [`for`](#for), [`switch`](#switch), [`defer`](#defer-and-errdefer)
- [Functions](#functions): [parameters](#parameters), [results that point somewhere](#results-that-point-somewhere), [overloads](#overloads), [functions like methods](#functions-like-methods), [`main`](#main)
- [Structs](#structs): [fields](#fields), [methods](#methods), [constructors](#constructors), [destructors](#destructors), [operators of types](#operators-of-types), [`ref struct`](#ref-struct), [layout](#layout)
- [Classes](#classes), [enums](#enums), [interfaces](#interfaces), [unions](#unions), [other names for types](#other-names-for-types)
- [Errors](#errors)
- [Ownership](#ownership): [moving](#moving), [borrowing](#borrowing), [when things end](#when-things-end)
- [Generic code](#generic-code)
- [Code at compile time](#code-at-compile-time): [`comptime`](#comptime), [asking about types](#asking-about-types), [the target](#the-target)
- [Threads](#threads)
- [Unsafe code](#unsafe-code): [raw pointers](#raw-pointers), [assembly](#assembly)
- [C and C++](#c-and-c): [headers of C](#headers-of-c), [functions for C](#functions-for-c), [headers of C++](#headers-of-c-1), [programs for the web](#programs-for-the-web)
- [Built-in functions](#built-in-functions) and [attributes](#attributes)
- [Modules and projects](#modules-and-projects), [tests](#tests), [the compiler](#the-compiler)
- [What the compiler says](#what-the-compiler-says) and [when a check fails](#when-a-check-fails)

## Files and names

A file ends in `.tempra`, is text in UTF-8, and is one module. It holds imports, types, functions, global variables and tests, in any order. A name can be used above the place where it is declared.

```tempra
import std.console;

void main()
{
    greet(Person { name = "Ada" }); // Both stand further down.
}

void greet(Person person)
{
    console.printLine("{greeting}, {person.name}!");
}

struct Person
{
    string name;
}

val greeting = "Hello";
```
```text
Hello, Ada!
```

Statements such as a call or a loop stand in functions only. Nothing runs just because a file is imported.

### Comments

```tempra
// To the end of the line.

/* From here
   to here. */

/// Documentation for what follows, in Markdown. Editors show it, and `tempra docs` makes pages from it.
void draw()
{
}
```

A `/* */` ends at the first `*/`, so comments of this kind cannot stand inside of each other. For a few lines of code that should be left out for a while, `//` in front of each is the better way, and every editor has a key for it.

Documentation belongs in front of a type, a function, a method, a field, or a value of an enum. The first sentence stands alone in lists, so it should say what the thing is for. A name in backquotes, as in `` `readText` ``, becomes a link if there is something with that name. Lines with four spaces in front are an example. Comments at the start of a file, with an empty line after them, are about the whole module:

```tempra
// Distances on a map.
//
//     val far = distances.between(home, work);

/// How far it is from one place to another, in meters.
///
/// The places can be in any order. The result is never negative.
public float64 between(float64 from, float64 to)
{
    return (from - to).abs();
}
```

### Names and style

A name consists of letters of English, digits and `_`, and does not begin with a digit. By convention, types and the values of enums begin with a capital letter, as in `FileKind.Folder`, and everything else with a small one, as in `readText`. `tempra format` puts everything else into the usual style, with braces on lines of their own.

| What | How it is written | Examples |
|---|---|---|
| Types, values of enums | Every word begins with a capital letter | `Person`, `FileKind.Folder` |
| Functions, methods, fields, variables, parameters | The first word is small | `readText`, `lineCount` |
| Constants and global variables | The same | `math.pi` |
| Files and folders | The same | `textView.tempra` |
| Type parameters | One capital letter, or a word like a type | `T`, `Key` |

A `bool` reads well if it is a statement that can be true: `isEmpty`, `hasColors`. A function that does something begins with a verb.

A local variable cannot have the name of another local variable or parameter that is still there. In other languages, the inner one hides the outer one, and sooner or later somebody changes the wrong one. A name can come again after its block has ended, and it can be that of a module or of a built-in function:

```tempra
for (i in 0..3) {}
for (i in 0..5) {}     // The first 'i' is gone.
val count = 1;
if (count == 1)
{
    val count = 2; // Error: 'count' is already declared in this function.
}
```

### Keywords

These words cannot be names:

`abstract` `as` `asm` `async` `await` `base` `break` `catch` `class` `comptime` `continue` `defer` `discard` `else` `enum` `errdefer` `extern` `fail` `false` `for` `if` `import` `in` `interface` `internal` `new` `null` `operator` `override` `own` `private` `protected` `public` `raw` `ref` `return` `static` `struct` `switch` `this` `true` `try` `type` `union` `unsafe` `val` `var` `virtual` `while` `yield`

`async`, `await` and `yield` have no meaning yet. The words `from`, `is`, `test`, `open`, `packed`, `throws`, `c` and `cpp` only mean something in certain places, and can be names.

If a header of C or a JSON text uses a keyword as a name, it works after a dot: `event.type`. For the fields of your own structs in JSON, add an `_`, as in `type_`.

## Literals

### Numbers

| Written | Meaning |
|---|---|
| `255`, `1_000_000` | A whole number. An `_` can stand between digits |
| `0xFF`, `0b1010`, `0o17` | The same in base 16, 2 and 8 |
| `1.5`, `6.02e23`, `1e-3` | A number with a fraction |

There are digits on both sides of the point: `0.5`, and not `.5` or `5.`. A `-` in front is an operator, and `-5` still counts as a literal. There are no endings such as the `u` or `f` of C, because they are not needed.

A literal has no type of its own. It takes the one that is needed, if its value fits there, and is otherwise an `int32` or a `float64`. If it is too large for an `int32`, it is an `int64`. A whole number can become one with a fraction, but not the other way round:

```tempra
uint8 small = 200;
float32 half = 0.5;
float64 three = 3;
val number = 7;
uint8 large = 300; // Error: 300 does not fit in 'uint8'.
```

"Needed" is what the other side says: the type of the variable, the parameter, or the other operand. So `size * 2` works for a `size` of any number type. If nothing says it, write the type at the variable. The number is checked while compiling, so a literal that compiles is never cut off.

### Characters

`'a'` is one character. It fits into a `char8` if it is a part of ASCII, and into a `char16` or `char32` otherwise. Without a type that is needed, `'a'` is a `char8`, and `'ß'` a `char32`.

Characters are not numbers. They can be compared, and stand in ranges, but calculating needs a [`cast`](#conversions) in both directions:

```tempra
import std.console;

void main()
{
    val letter = 'c';
    val place = cast<int32>(letter) - cast<int32>('a');
    val next = cast<char8>(cast<int32>(letter) + 1);
    console.printLine("{letter} is number {place}, before {next}. {letter >= 'a' && letter <= 'z'}");
}
```
```text
c is number 2, before d. true
```

These work in characters and in texts:

| Written | Meaning |
|---|---|
| `\n` `\r` `\t` | New line, carriage return, tab |
| `\0` | The character with the number 0 |
| `\\` `\'` `\"` | Backslash and quotes |
| `\x41` | A byte in base 16 |
| `\u{20AC}` | A character of Unicode in base 16 |

### Text

A text stands in double quotes on one line. `{value}` puts a value into it, and `{{` and `}}` are braces. Any expression can stand in the braces, also one with texts of its own, but not a `\`.

```tempra
import std.console;

void main()
{
    val names = ["Ada", "Bob"];
    console.printLine("{names.length} names, and the first is {names[0].toUpper()}.");
    console.printLine("{if (names.length == 1) "one" else "many"}, in {{braces}}");
}
```
```text
2 names, and the first is ADA.
many, in {braces}
```

What can stand there are numbers, characters, `bool`, texts, enums without data, optionals of these, which show `null` if there is nothing, and every type that has [`Formattable`](library/core.basics.md#formattable). A struct, or an enum with data, has to ask for it, and is then [written with all that is in it](#structs-as-text). Texts are not put together with `+`. Use braces, [`append`](library/core.basics.md#string), or [`join`](library/core.texts.md#join).

A `=` at the end of the braces also writes the code in front of it. That is quick for a look into a running program, and a format can follow:

```tempra
import std.console;

void main()
{
    val count = 3;
    val size = 2.5;
    console.printLine("{count=}, {count * 2=}, {size=:.2}");
}
```
```text
count = 3, count * 2 = 6, size = 2.50
```

A text between `"""` can have several lines, and `\` and `"` mean nothing special there. It begins after the first line break and ends before the last one. All lines lose the spaces that stand in front of the closing quotes:

```tempra
import std.console;

void main()
{
    val count = 2;
    val path = """
        C:\new\table
          {count} files
        """;
    console.printLine(path);
}
```
```text
C:\new\table
  2 files
```

After a `:`, a value can have a format. All parts are optional, and stand in this order:

| Part | Meaning |
|---|---|
| `<` `^` `>` | Left, center or right in the width |
| `0` | Zeros in front of a number, up to the width |
| `12` | The width: at least this many characters |
| `.3` | The precision: digits after the point |
| `x` `b` `e` | Base 16, base 2, or with an exponent |

```tempra
import std.console;

void main()
{
    console.printLine("[{7:4}] [{"a":^5}] [{-7:05}] [{3.14159:.2}] [{255:08b}] [{1234.5:.1e}]");
}
```
```text
[   7] [  a  ] [-0007] [3.14] [11111111] [1.2e+03]
```

An `x` and `b` write no prefix, so `0x{number:x}` adds one. The width counts letters, and a text that is longer than the width is not cut off. The precision rounds. For a text, there is no precision. Your own types get the same options in their method `format`, and decide what they mean.

A text with values is put together where it is needed. `console.printLine` and others take a `Format`, and write the pieces one after the other without making a `string` first. Where a `string` is needed, one is made:

```tempra
val number = 5;
string label = "Number {number}";
val same = "Number {number}";
val isSame = label == same;
```

### Lists

`[1, 2, 3]` has the items one after the other, and `[0; 100]` has the same value 100 times. That is an array, or whatever is needed: a `List`, a `Set` or a slice.

```tempra
val row = [1, 2, 3];
List<string> names = ["Ada", "Bob"];
var Set<int32> primes = [2, 3, 5];
[16]uint8 zeros = [0; 16];
```

All items have one type, which comes from what is needed or from the first item. Without a type, `[1, 2, 3]` is an array, and cannot grow. If you want to add something later, write `List`:

```tempra
val fixed = [1, 2, 3];
fixed.add(4); // Error: '[3]int32' has no member named 'add'.
var List<int32> growing = [1, 2, 3];
growing.add(4);
```

An empty `[]` needs a type from somewhere, as in `List<string> names = [];`. A last comma may follow the last item, which is practical if each item has a line of its own. `new [1, 2, 3]` puts the items into memory of their own.

A map has a key and a `:` in front of each value:

```tempra
import std.console;

void main()
{
    Map<string, int32> ages = ["Ada": 36, "Bob": 41];
    for (name, age in ages)
    {
        console.printLine("{name} is {age}");
    }
    var Map<string, int32> points = [];
    points.set("Cleo", 3);
    console.printLine("{points.length}");
}
```
```text
Ada is 36
Bob is 41
1
```

It works wherever a `Map` is wanted: for a variable or field with this type, as an argument, and as a result. `val ages = ["Ada": 36];` is an error, because it could not tell whether the keys are borrowed or owned. The keys keep their order. The same number or text twice is an error.

## Types

A type is read from left to right. `?*[]int32` is an optional pointer to a slice of `int32`. Parentheses group where that is needed.

| Type | What it is | More |
|---|---|---|
| `int32`, `float64`, `bool`, `char8` | One simple value | [numbers](#number-types) |
| `str`, `string` | A text that is borrowed, or owned | [text](#text-types) |
| `[4]T`, `[]T` | A fixed number of values, or a view of some values | [arrays and slices](#arrays-and-slices) |
| `*T`, `*var T`, `own *T` | The place of a value | [pointers](#pointers) |
| `?T` | A value or nothing | [optionals](#optionals) |
| `E!T` | A value or an error | [results](#results) |
| `int32(str)` | A function | [functions](#function-types) |
| `vector<float32, 4>` | Numbers that are calculated at once | [vectors](#vectors) |
| `List<T>`, `Map<K, V>`, `Set<T>` | Values that can become more | [collections](library/core.collections.md) |
| `Person` | Your own [struct](#structs), [class](#classes), [enum](#enums), [interface](#interfaces) or [union](#unions) | |

Every type is either *copied* or *moved* when a value goes from one place to another. Simple values are copied. What owns something, such as a `string` or a `List`, is moved, and then the old place is empty. [Moving](#moving) has the details.

### Number types

| Type | Values |
|---|---|
| `int8` to `int128` | Whole numbers |
| `uint8` to `uint128` | Whole numbers that are not negative |
| `int1` to `int65535`, `uint1` to `uint65535` | Any other number of bits |
| `isize`, `usize` | As wide as an address. Lengths and indexes are `usize` |
| `float16`, `float32`, `float64`, `float128` | Numbers with a fraction, as IEEE 754 defines them |
| `bfloat16` | As wide as `float16`, with the range of `float32` and less precision |
| `float8` to `float128` | Any other number of bits. They are calculated in the next larger type of the processor and then rounded, or in software. This is the same on every system |
| `bool` | `true` and `false` |
| `char8`, `char16` | One unit of UTF-8 or UTF-16 |
| `char32` | One character of Unicode |
| `void` | No value. Only functions can have it as their result |
| `never` | The result of a function that does not come back. Such a function must not have a way to its end |

```tempra
never stop(str reason)
{
    panic(reason);
}

int32 sizeOfShoe(int32 length)
{
    if (length > 0)
    {
        return length / 7 * 10;
    }
    stop("no such foot"); // No 'return' is needed after this.
}
```

Which one to take? `int32` for counting, `float64` for measuring, and `usize` for everything that has to do with lengths and positions. Smaller types save memory only if there are many of them in a row. `uint` types are for bits, colors and data formats. They are no good way to say that a number is never negative, because `a - b` of two of them does not fit if `b` is larger, and stops the program.

```tempra
import std.console;

void main()
{
    console.printLine("{maxValue<int32>()} {minValue<int8>()} {maxValue<uint3>()}");
    console.printLine("{sizeOf<int64>()} bytes, and {sizeOf<int44>()} for an int44");
}
```
```text
2147483647 -128 7
8 bytes, and 8 for an int44
```

Numbers with a size such as `int44` take whole bytes in memory, rounded up to 1, 2, 4, 8 or a multiple of 8 bytes. In a `packed struct` they take exactly their bits.

### Conversions

A number becomes one of another type by itself if every value fits there: `int32` to `int64`, `uint8` to `int16`, `float32` to `float64`. `usize` counts as a number of 32 to 64 bits, so `uint32` fits into it, and it fits into `uint64`. In a calculation, the smaller type becomes the larger one.

Everything else has to be written:

| Written | What it does |
|---|---|
| `cast<To>(value)` | Converts, and stops the program if the value does not fit. A fraction is cut off |
| `truncate<To>(value)` | Keeps only the bits that fit |
| `value.tryCast<To>()` | Gives null if the value does not fit |
| `bitCast<To>(value)` | The same bytes as another type of the same size |

`cast` also works from and to characters and enums. Between a whole number and one with a fraction there is always a `cast`, so that nobody loses the fraction of `7 / 2` by accident.

```tempra
int32 count = 3;
int64 wide = count;
float64 share = cast<float64>(count) / 2;
char8 letter = cast<char8>(65);
uint32 other = count; // Error: Expected 'uint32', found 'int32'.
```

If two types meet in a calculation, the result has the one that holds all values of both. If neither does, it is an error, and you say with a `cast` what you mean. Comparisons follow the same rule, so nobody compares an `int32` with a `uint32` by accident:

```tempra
int8 small = 1;
int16 medium = 2;
int16 sum = small + medium;
uint8 positive = 3;
val mixed = small + positive; // Error: 'int8' and 'uint8' cannot be combined.
```

The four ways to convert differ when the value does not fit:

```tempra
import std.console;

void main()
{
    int32 number = 300;
    console.printLine("{truncate<uint8>(number)}");           // 300 is 256 + 44.
    console.printLine("{number.tryCast<uint8>() ?? 255}");    // Null, so it is 255.
    console.printLine("{cast<int32>(-2.9)} {cast<int32>(2.9)}");
    console.printLine("{bitCast<uint32>(cast<float32>(1)):x}");
}
```
```text
44
255
-2 2
3f800000
```

`cast<uint8>(number)` would stop the program there, with the line and a reason. Take `cast` where a value that does not fit is a mistake in the program, and `tryCast` where it can come from outside, such as from a file.

Other conversions that happen by themselves:

- `T` to `?T`, and `null` to any `?T`.
- `*var T` to `*T`, and `[]var T` to `[]T`.
- `own *T` to `*T` or `*var T`, where it is only borrowed.
- A `string` to `str`, and lists, arrays and everything with `Sequence` to a slice, where they are only borrowed.
- A pointer to an object to one of its base class or of an interface that it has.
- A text with values to a `string` or a `Format`.
- `never` to everything.

### Text types

| Type | What it is |
|---|---|
| `str` | Another name for `[]char8`: an address and a length. It borrows the text |
| `string` | A struct that owns its text and can grow |

A literal can be both without a copy. `string(text)` makes a text of its own, and so does `text.clone()` for a `string`. A `string` becomes a `str` by itself wherever one is needed. The other way always has to be written, because it copies.

| Where | Take | Because |
|---|---|---|
| A parameter that is only read | `str` | It takes every kind of text, and copies nothing |
| A parameter that is kept | `own string` | The caller can give a text away instead of copying it |
| A field | `string` | The struct lives as long as it wants |
| A field of a [`ref struct`](#ref-struct) | `str` | It only looks at the text for a while |
| A result that was put together | `string` | Nobody else has it |
| A result that is part of a parameter | `str` | It is there already |

```tempra
import std.console;

struct Contact
{
    string name;
    string mail;
}

/// A part of the parameter, so nothing is copied.
str domainOf(str mail)
{
    return (mail.cutLast("@") ?? return "").after;
}

Contact read(str line)
{
    val parts = line.cut(",") ?? return Contact { name = string(line), mail = "" };
    return Contact { name = string(parts.before.trim()), mail = string(parts.after.trim()) };
}

void main()
{
    val contact = read("Ada, ada@example.org");
    console.printLine("{contact.name}: {domainOf(contact.mail)}");
}
```
```text
Ada: example.org
```

Text is UTF-8, so a letter of English takes one byte, and others take up to four. `length`, indexes and slices count bytes, and `text.characters()` goes over whole characters:

```tempra
import std.console;

void main()
{
    val word = "größe";
    var usize count = 0;
    for (_ in word.characters())
    {
        count += 1;
    }
    console.printLine("{word.length} bytes, {count} characters, {word[..2]}");
}
```
```text
7 bytes, 5 characters, gr
```

Positions that you get from `find` and the like are always between two characters. If you calculate them yourself, a slice can end in the middle of one. Then it is no good UTF-8, but nothing worse happens. Texts are compared byte by byte, with `==` and with `<`. What a language thinks about the order of `ä` and `z` is not in there.

### Arrays and slices

`[4]int32` is an array: four numbers in a row, which are the value itself. The length is known while compiling. Arrays are compared and copied as a whole.

`[]int32` is a slice: an address and a length. It borrows items that belong to something else. `[]var int32` can change them, and `own []int32` owns them in memory of its own.

```tempra
var [4]int32 row = [1, 2, 3, 4];
[]int32 middle = row[1..3];
val sum = middle[0] + middle[1];
[]var int32 changing = &var row[..2];
changing[0] = 10;
own []int32 many = new [0; 1000];
```

`x[2..5]` has the items 2, 3 and 4. Either side can be left out. `length` is the number of items. An index or a range that is not there stops the program, and the compiler refuses it if it can see that already:

```tempra
val row = [1, 2, 3];
val last = row[3]; // Error: This index is outside the array, which has 3 elements.
```

An index is a `usize`. A literal fits, and other numbers need a `cast`.

A function that reads some values in a row should take a slice. Then it works for arrays, lists, and parts of both, and [functions for slices](library/core.slices.md) such as `sort`, `find` and `sum` work on all of them too:

```tempra
import std.console;

float64 average([]float64 values)
{
    return if (values.length == 0) 0 else values.sum() / cast<float64>(values.length);
}

void doubleAll([]var float64 values)
{
    for (var value in values)
    {
        value *= 2;
    }
}

void main()
{
    var List<float64> list = [1, 2, 6];
    doubleAll(var list);
    console.printLine("{average(list)} {average(list[..2])} {average([4, 5])}");
}
```
```text
6.0 3.0 4.5
```

| You need | Take |
|---|---|
| A few values, always the same number | `[4]T` |
| A row that grows and shrinks | `List<T>` |
| A row whose length is known when it is made | `own []T`, from `new [value; count]` |
| To read or change a row that somebody else has | `[]T` or `[]var T` |

A large array in a function lies on the stack, which has a few megabytes. Put it into memory of its own with `new [0; count]` if it has more than some thousand items.

### Pointers

| Type | What it is | How it is made |
|---|---|---|
| `*T` | Borrowed, to read | `&place` |
| `*var T` | Borrowed, to change. Nobody else can use the value in the meantime | `&var place` |
| `own *T` | Owns a value in memory of its own | `new T(...)` |
| `raw *T`, `raw *var T` | An address that nobody checks | from C, or from a pointer |

A pointer is never null unless its type has a `?` in front, and that costs no space. `*pointer` is the value. Fields and methods need no `*`: `pointer.name`.

```tempra
import std.console;

struct Counter
{
    int32 count = 0;
}

void increase(*var Counter counter)
{
    counter.count += 1;
}

void main()
{
    var counter = Counter {};
    increase(&var counter);
    val pointer = &var counter;
    pointer.count += 10;
    *pointer = Counter { count = pointer.count * 2 }; // Another value at the same place.
    console.printLine("{counter.count}");
}
```
```text
22
```

Most code needs no pointers to pass values, because parameters [never copy anyway](#parameters). `void increase(var Counter counter)` does the same as the function above. Pointers are for these cases:

- Something points to a place for a while: the best item of a list, or the node of a tree where a search has arrived.
- A value has another one of its own type inside, as in a tree or a list with links: `?own *Node next`.
- A value can be of several types: `own *Shape` for an interface or a class.
- A result says where something is, or that there is none: `?*T`.

A pointer to an interface or an `own` pointer to a class can lead to a value of another type that fits. Two pointers are equal if they lead to the same place, no matter what is there. `*a == *b` compares the values.

### Optionals

A `?T` is a `T` or `null`. It can only be used after a check, and the compiler follows the checks:

```tempra
void show(?int32 age, ?string name)
{
    if (age != null && age > 17)
    {
        val next = age + 1; // Here it is an int32.
    }
    if (name == null)
    {
        return;
    }
    val length = name.length; // Here it is a string.
    val years = age ?? 0;
    val sum = age + 1; // Error: '+' does not work on '?int32'.
}
```

In a condition, `val` checks a value and gives it a name in one step. The name stands for the value itself, and not for the optional. That is the way for the result of a call, because the next call could give something else:

```tempra
import std.console;

?int32 numberIn(str text)
{
    return text.parse<int32>() catch (_) null;
}

void main()
{
    if (val number = numberIn("42"))
    {
        console.printLine("{number + 1}");
    }
    var names = ["Ada", "Bob"].toList();
    while (val name = names.removeLast())
    {
        console.printLine("{name}");
    }
    if (numberIn("x") == null || !(3 in 0..3))
    {
        console.printLine("no number");
    }
}
```
```text
43
Bob
Ada
no number
```

- It works in an `if`, as a statement or as a value, in a `while`, and in the condition of a case. Other conditions can stand next to it, joined with `&&`: `if (val user = find(id) && user.isActive)`. Behind `||` or `!`, the name could stand for nothing, and that is an error.
- `var` in place of `val` makes a variable that can change.
- A value that cannot be copied moves out of a variable, as with `val name = other;`. `if (val name = &place)` only looks at it, and `&var place` can change it in place.
- What the condition makes only to find the value ends before any of the blocks begins. So a lock that is taken for it is free again in both, also in the `else`.

The checks above work for local variables, parameters, and fields of them, until something may change them:

```tempra
import std.console;

struct Player
{
    ?string team = null;
}

void show(Player player, Map<string, int32> points)
{
    if (player.team == null)
    {
        return;
    }
    // From here on, the team is there.
    val found = points.get(player.team);
    if (found != null)
    {
        console.printLine("{player.team} has {*found} points.");
    }
}

void main()
{
    var points = Map<string, int32>();
    points.set("Red", 3);
    show(Player { team = "Red" }, points);
    show(Player {}, points);
}
```
```text
Red has 3 points.
```

The check counts until something may have changed the value, such as a method with `var` or a short function that uses it. Then the compiler asks for another one.

`a ?? b` is `a` if there is something, and `b` otherwise. `b` can also be `return`, `fail`, `break`, `continue`, or a function that never comes back. That is the usual way to deal with nothing at the start of a function, and the rest of it can forget about `null`:

```tempra
/// The number behind the `=` in a line, or 0.
int32 valueIn(str line)
{
    val parts = line.cut("=") ?? return 0;
    return parts.after.trim().parse<int32>() catch (_) 0;
}
```

An optional can be compared with a plain value: `age == 18` is false if there is no age. There is no `??` for assignments, and no `?.` for calls. A `??` with a `return` does the same and shows where it goes.

### Results

`E!T` is a `T` or an error of the type `E`, which is an enum. `!T` is a `T` or any error: the compiler collects the errors that can happen in the function. See [errors](#errors).

| Type | Says |
|---|---|
| `?T` | There may be nothing, and that is all there is to know |
| `E!T` | It may fail, and `E` says why |
| `E!void` | It gives nothing back, but it may fail |
| `E!?T` | It may fail, and if it does not, there may be nothing |

`find` gives a `?usize`, because "not found" needs no reason. `files.readText` gives a `FileError!string`, because it matters why.

### Function types

`int32(str, bool)` is a function that takes a `str` and a `bool` and gives an `int32`. The parameters can have `var` and `own`.

| Type | What it is |
|---|---|
| `void(int32)` | A borrowed function, with what it uses from around it |
| `own void(int32)` | One that owns what it uses, so that it can be kept |
| `raw void(int32)` | Only the address of a function, as C has it |

The name of a function is a value of such a type, and so is a [short function](#short-functions):

```tempra
import std.console;

int32 twice(int32 number)
{
    return number * 2;
}

int32 apply(int32(int32) change, int32 number)
{
    return change(change(number));
}

struct Command
{
    string name;
    own void(str) run;
}

void main()
{
    console.printLine("{apply(twice, 5)} {apply((number) => number - 1, 5)}");
    val mark = string("->");
    val commands = [Command { name = "say", run = own (text) => console.printLine("{mark} {text}") }];
    commands[0].run("Hello");
}
```
```text
20 3
-> Hello
```

A parameter should be a borrowed function if it is only called before the function returns, as in `sortBy`. It takes everything, also an owned one. Take an `own` one if you keep it, as `Command` does here.

A prefix belongs to the result: `*Node(int32)` gives a pointer. `own (*Node(int32))` is an owned function that does so.

### Vectors

`vector<float32, 4>` holds a few numbers that the processor calculates at once. The operators work on each pair of items, and a single number goes with every item:

```tempra
import std.console;

void main()
{
    vector<float32, 4> a = [1, 2, 3, 4];
    val b = a * 2.0 + a;
    console.printLine("{b[0]} {b[3]}");
}
```
```text
3.0 12.0
```

The number of items is best one that processors have, which is 4 or 8 for `float32`, and 2 or 4 for `float64`. Others work, and are put together from these. An ordinary loop over a slice often becomes the same code by itself with `-O2`, so measure before you write a vector by hand. They are worth it where the values belong together anyway, such as the four parts of a color.

## Variables

### Local variables

```tempra
val name = "Ada";         // The type comes from the value. It cannot change.
var count = 0;            // The same, and it can change.
int32 lives = 3;          // With a type. It cannot change.
var ?int32 best = null;   // With a type, and it can change.
int32 later;              // Gets its value further down, once.
later = 5;
val sum = count + lives + later;
```

`val` and `var` take the type from the value, and a type in front of the name says it. Write the type where it is not clear from the value, or where it should be another one: `int64 total = 0;`. Without `var`, nothing about the variable can change, not even its fields or the items of a list in it. That is why `val` is the usual one, and a `var` tells the reader to watch out.

A variable has to have a value on every way to a place where it is read. One without `var` gets a value exactly once. That helps where a value depends on a condition:

```tempra
import std.console;

void main()
{
    val hour = 9;
    str greeting;
    if (hour < 12)
    {
        greeting = "Good morning";
    }
    else
    {
        greeting = "Hello";
    }
    console.printLine(greeting);

    var List<int32> numbers = [1, 2];
    numbers.add(3);
    List<int32> fixed = [1, 2];
    fixed.add(3); // Error: Cannot call 'add' on 'fixed', because it is immutable.
}
```

It exists until the end of the block that it is declared in. See [when things end](#when-things-end). A name can be used once in a function: an inner block cannot have another variable with the name of an outer one. Two blocks next to each other can.

### Global variables

They stand outside of functions, and their value is worked out while compiling. So nothing runs before `main`.

```tempra
import std.atomics;

int32 mostPlayers = 8;
val names = ["red", "green"];
atomics.Atomic<int32> visitors = atomics.Atomic<int32>(0);
var int32 plain = 0;

void count()
{
    visitors.add(1);
    unsafe
    {
        plain += 1;
    }
}

void wrong()
{
    plain += 1; // Error: Using 'plain' is unsafe, because all threads can change it at once.
}
```

A global with `var` can only be used in `unsafe` code, because two threads could change it at once. An `Atomic` or a `Locked` needs neither.

Constants such as tables, limits and names are what globals are good for. What changes while the program runs is better in a struct that `main` makes and hands on. Then every function says what it needs, and a test can start with a fresh one.

## Expressions

### Operators

From those that bind most to those that bind least:

| Operators | Meaning |
|---|---|
| `a.b` `a(b)` `a[b]` `a[b..c]` `a { b = c }` `.{ b = c }` `.(b)` | Members, calls, items, parts, new values |
| `-a` `!a` `~a` `*a` `&a` `&var a` `try a` `comptime a` `unsafe a` | One value |
| `*` `/` `%` `*%` | Products |
| `+` `-` `+%` `-%` | Sums |
| `<<` `>>` | Shifts |
| `&` | Bits that both have |
| `^` | Bits that one has |
| `\|` | Bits that one or both have |
| `==` `!=` `<` `<=` `>` `>=` | Comparisons. They cannot follow each other: `a < b < c` is an error |
| `a is .B(c)` | Whether an enum [has a value](#is) |
| `a in b..c` `a in b..=c` | Whether it is [in a range](#ranges-as-a-test) |
| `val a = b` | Whether there is a value, [and its name](#optionals). Only in a condition |
| `&&` | Both. The right side only counts if the left one is true |
| `\|\|` | One of them. The right side only counts if the left one is false |
| `??` | What to take instead of `null` |

Bit operators bind more than comparisons, so `flags & mask == 0` means what it looks like. An argument is worked out before the one on its right.

```tempra
import std.console;

void main()
{
    console.printLine("{7 / 2} {-7 / 2} {7.0 / 2}");
    console.printLine("{7 % 3} {-7 % 3} {5.5 % 2}");
    val flags = 0b1010;
    console.printLine("{flags & 0b0010 != 0} {(flags | 1):b} {flags >> 1:b}");
    List<int32> items = [];
    console.printLine("{items.length > 0 && items[0] == 1}");
}
```
```text
3 -3 3.5
1 -1 1.5
true 1011 101
false
```

Dividing whole numbers rounds toward zero, and the result of `%` has the sign of the left side. `>>` on a signed number keeps the sign. A shift by as many bits as the type has, or more, stops the program, and so does a division of whole numbers by zero. A `float64` that is divided by zero is infinite, as in every language.

The last line shows why the order matters: if the list is empty, `items[0]` is never looked at.

Be careful with `==` on numbers with a fraction. `1.1 + 2.2` is not exactly `3.3`, because a computer cannot store these numbers exactly. Compare the distance instead, `(a - b).abs() < 0.001`, or count in the smallest unit: cents and not dollars.

`==` works on numbers, characters, `bool`, texts, pointers (the same place), enums, and arrays, optionals and structs whose parts have it. `<` works on numbers and characters, and on types with `<=>`.

### Ranges as a test

`c in 'a'..='z'` is true if the value is in the range. `..` leaves the end out, and `..=` takes it in, as in a loop. It works for numbers and characters, and for a whole number between numbers with a fraction.

```tempra
bool isPartOfName(char8 letter)
{
    return letter in 'a'..='z' || letter in '0'..='9' || letter == '_';
}

bool isInside(int32 x, int32 width) => x in 0..width;
```

Each of the three values is computed once, from left to right, which `c >= 'a' && c <= 'z'` does not promise for a `c` that is a call. A range between two constants that is empty is an error. For the items of a list, there is `list.contains(x)`. `!(x in 0..10)` is the opposite.

### Overflow

If the result of `+`, `-` or `*` does not fit, the program stops, as long as it is built without optimization. An optimized program wraps around, unless it is built with `--overflow stop`. It is never undefined.

So a program that you try out finds the mistake, and one that is built for speed does not pay for looking. If a wrong number would be bad and not only ugly, as with money or the size of a memory block, build with `--overflow stop`, or use the functions that give null.

`+%`, `-%` and `*%` wrap around on purpose, in every build. That is what a checksum or a random generator needs. `tryAdd`, `trySubtract` and `tryMultiply` give null instead, for numbers that come from outside.

```tempra
import std.console;

void main()
{
    uint8 number = 250;
    console.printLine("{number +% 10} {number.tryAdd(10) == null}");
}
```
```text
4 true
```

### `if` as a value

`if (a) b else c` is `b` or `c`. There is always an `else`. Either side can be a jump, such as `return`. Inside of a larger expression, it needs parentheses.

```tempra
int32 score = 7;
val grade = if (score > 9) "great" else if (score > 5) "good" else "hm";
val next = 1 + (if (score > 9) 0 else score);
```

It is there for short choices. There is no `a ? b : c`. If the sides need more than a value, declare the variable first and give it a value in an ordinary `if`, as [above](#local-variables).

`switch` works as a value in the same way, as [described below](#switch).

### Short functions

`(a, b) => a + b` is a function without a name. The types of its parameters come from where it is used, or are written: `(int32 a) => a * 2`. After the `=>` stands a value, or a block.

```tempra
import std.console;

struct City
{
    string name;
    int32 people;
}

void main()
{
    var List<City> cities = [City { name = "Bern", people = 134 }, City { name = "Genf", people = 203 }];
    cities.sortBy((a, b) => a.people > b.people);
    console.printLine("{cities[0].name}");

    // It can use a variable from around it.
    val least = 150;
    cities.removeWhere((city) => city.people < least);
    console.printLine("{cities.length}");
}
```
```text
Genf
1
```

It borrows the variables around it, and so it cannot outlive them. With `own` in front, it takes them over instead: `own () => run(server)`. Then it can be stored, returned, or given to a thread.

```tempra
import std.console;

own int32(int32) adder(int32 amount)
{
    return own (number) => number + amount;
}

void main()
{
    val addTen = adder(10);
    console.printLine("{addTen(5)}");
}
```
```text
15
```

Without the `own`, `adder` would be an error: `amount` ends with the function, and what is returned would still look at it.

### `new`

`new` makes a value in memory of its own, and gives a pointer that owns it.

| Written | Type |
|---|---|
| `new Node(1, 2)` | `own *Node`, with a constructor |
| `new Node { value = 1 }` | `own *Node`, with fields |
| `new .(1, 2)`, `new .{ value = 1 }` | The same for [a type that is known](#types-that-are-known) |
| `new int32(5)` | `own *int32` |
| `new [1, 2, 3]` | `own []int32` with these items |
| `new [0; count]` | `own []int32` with this many. The number can come from a calculation |

If there is no memory left, the program stops. `new?` in place of `new` gives null then.

There is no `delete`. The value ends when its owner does, and the memory is free again. Most programs need `new` rarely, because `string`, `List` and `Map` get their memory themselves. It is for objects of [classes](#classes), for values that contain others of their own type, and for rows of a fixed length:

```tempra
import std.console;

struct Node
{
    int32 value;
    ?own *Node left = null;
    ?own *Node right = null;
}

void insert(var ?own *Node place, int32 value)
{
    if (place == null)
    {
        place = new Node { value = value };
    }
    else if (value < place.value)
    {
        insert(var place.left, value);
    }
    else
    {
        insert(var place.right, value);
    }
}

void show(?*Node node)
{
    if (node != null)
    {
        show(node.left);
        console.print("{node.value} ");
        show(node.right);
    }
}

void main()
{
    var ?own *Node tree = null;
    for (value in [5, 2, 8, 1])
    {
        insert(var tree, value);
    }
    show(tree);
    console.printLine("");
}
```
```text
1 2 5 8 
```

## Statements

A block stands in braces and has its own variables. The body of `if`, `while` and `for` is always a block.

### Assignments

`a = b;` gives a place another value, and ends the old one. `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`, `+%=`, `-%=` and `*%=` calculate with the old one. An assignment has no value, so it cannot be part of an expression. There is no `++`.

The value is worked out first, and then the old one ends. So `text = text.trim().toUpper();` is fine. `exchange(var place, value)` puts a new value in and gives you the old one, and `items.swap(i, j)` lets two items of a list change places.

A result that is not used is an error, because forgetting it is mostly a mistake: `text.trim();` alone changes nothing. `_ = f();` ignores it on purpose. Functions with [`@optionalResult`](#attributes) and those of C do not need that.

### `if`

```tempra
void check(int32 number)
{
    if (number < 0)
    {
        return;
    }
    else if (number == 0)
    {
        panic("zero");
    }
    else
    {
    }
}
```

The condition is a `bool`. Numbers and pointers are none, so `if (count)` has to be `if (count != 0)`. After `if (a == null) { return; }`, the compiler knows that `a` is there. See [optionals](#optionals).

### `is`

`shape is .Circle` is true if an enum has this value. If data comes with it, the data can get names, which work where the condition is true:

```tempra
import std.console;

enum Shape
{
    Circle(float64 radius),
    Rectangle(float64 width, float64 height),
}

void show(Shape shape)
{
    if (shape is .Circle(radius))
    {
        console.printLine("a circle with the radius {radius}");
    }
    else if (shape is .Rectangle(width, height) && width == height)
    {
        console.printLine("a square of {width}");
    }
    else if (shape is .Rectangle)
    {
        console.printLine("a rectangle");
    }
}

void main()
{
    show(.Circle(2.5));
    show(.Rectangle(3, 3));
    show(.Rectangle(3, 4));
}
```
```text
a circle with the radius 2.5
a square of 3.0
a rectangle
```

The names work as in a [`switch`](#switch): `_` for what is not needed, `var radius` to change the data in place, `*radius` for a pointer to it, and `own shape is .Named(name)` to take it out. They are possible in the condition of an `if` or a `while`, alone or joined with `&&`. Behind `||` or `!`, they could stand for nothing, and that is an error.

Data that is an enum itself can have a [pattern of its own](#patterns-in-patterns): `if (shape is .Group(.Circle(radius)))`.

`val .Circle(radius) = shape else return;` takes the data out for the rest of the block. Behind the `else` stands what happens with every other value, and it has to leave: `return`, `fail`, `break`, `continue`, a call that never comes back, or a block that ends with one of these. It is for enums what `??` is for optionals:

```tempra
import std.console;

enum Token
{
    Number(int64 value),
    Word(string text),
    End,
}

int64 valueOf(Token token)
{
    val .Number(value) = token else return 0;
    return value;
}

string textOf(own Token token)
{
    val .Word(text) = own token else
    {
        console.printLine("This is no word.");
        return "";
    }
    return text;
}

void main()
{
    console.printLine("{valueOf(.Number(5))} {valueOf(.End)}");
    console.printLine(textOf(.Word("tea")));
}
```
```text
5 0
tea
```

Without `own`, the names borrow the data, and the value cannot change as long as they are used.

If every value needs an answer, take a `switch`. It is an error there if you forget one.

### `while`

`while (condition) { ... }` runs its block as long as the condition is true. `while (val line = lines.next())` runs it until there is [nothing more](#optionals). `break` leaves the loop, and `continue` goes on with the next round. `while (true)` without a `break` never ends, and the compiler knows that.

```tempra
import std.console;

void main()
{
    var number = 27;
    var steps = 0;
    while (number != 1)
    {
        number = if (number % 2 == 0) number / 2 else number * 3 + 1;
        steps += 1;
    }
    console.printLine("{steps} steps");
}
```
```text
111 steps
```

### `for`

| Written | Goes over |
|---|---|
| `for (i in 0..10)` | 0 to 9 |
| `for (i in 1..=10)` | 1 to 10 |
| `for (x in items)` | The items of an array, a slice, a list, a set or a text |
| `for (i, x in items)` | The same, with the index in front |
| `for (var x in items)` | The same, where `x` is the item itself and can be changed |
| `for (*x in &items)`, `for (*var x in &var items)` | The same, where `x` is a pointer to the item |
| `for (key, value in map)` | The keys and values of a map. The value can have `var` |
| `for ((x, y) in points)` | The fields of each item, which is a struct. `_` for those that are not needed |
| `for (x in iterator)` | What `next()` gives, until it is null |

```tempra
import std.console;

void main()
{
    var prices = [3, 8, 5];
    for (var price in prices)
    {
        price *= 2;
    }
    for (i, price in prices)
    {
        console.print("{i}:{price} ");
    }
    var stock = Map<string, int32>();
    stock.set("tea", 4);
    for (name, var count in stock)
    {
        count -= 1;
        console.printLine("{name} {count}");
    }
}
```
```text
0:6 1:16 2:10 tea 3
```

If a range ends before it starts, the loop does not run at all. The sequence cannot change while a loop goes over it, so `items.add(x)` in a loop over `items` is an error. Collect what is new in another list, or use the functions that remove by a condition, such as `items.removeWhere((x) => x < 0)`.

If an iterator is in a variable, the loop goes over a copy of it. Call `next()` yourself if you want to go on at the same place later, with `while (val line = lines.next())`.

The names in `for ((x, y) in points)` follow the same rules as in [`val (x, y) = point;`](#structs). They only look at the item, so what cannot be copied stays in it. An index can stand in front: `for (i, (x, _) in points)`.

Behind what a loop goes over, `by` says how far it goes in each round, and `reversed` lets it start at the end:

```tempra
val items = ["a", "b", "c"];
for (i in 0..10 by 3) {}            // 0, 3, 6 and 9
for (i in 0..10 reversed) {}        // 9 down to 0
for (i in 0..10 by 3 reversed) {}   // 9, 6, 3 and 0: the same ones as without 'reversed'
for (i, x in items by 2) {}         // Every other item, with its index
```

The step is above 0. The smaller end of a range always comes first, also with `reversed`. An iterator can only go forwards, one item at a time. `by` and `reversed` can be names everywhere else.

A loop can have a name in front, for a `break` or `continue` from an inner one:

```tempra
rows: for (row in 0..8)
{
    for (column in 0..8)
    {
        if (row * column == 12)
        {
            continue rows;
        }
    }
}
```

### `switch`

A `switch` picks the first case that fits. Every possible value needs one, or there is an `else`.

| Case | Fits |
|---|---|
| `1`, `'a'`, `"text"`, `true`, `limit` | This value. A name stands for a global variable |
| `1..=9` | A range of numbers or characters, both ends included |
| `.Red` | A value of an enum |
| `.Circle(radius)` | A value of an enum with data, which gets names |
| `.Circle(var radius)` | The same, to change the data in place |
| `.Circle(*radius)` | The same, with a pointer to it |
| `.Group(.Circle(radius))` | A value whose data is an enum, and has this value |
| `1, 2, 3` | One of these |
| `.Box(w, h) if (w == h)` | The same as without the `if`, but only if the condition is true as well |
| `else` | Everything |

After the `=>` stands a value, a call, an assignment, a jump, or a block. A comma follows, which can be left out after a block. There is no way from one case into the next.

As a value, a `switch` is good for tables:

```tempra
import std.console;

str sizeOfTown(int32 people)
{
    return switch (people)
    {
        0 => "nobody",
        1..=999 => "village",
        1_000..=99_999 => "town",
        else => "city",
    };
}

int32 daysIn(str month)
{
    return switch (month)
    {
        "february" => 28,
        "april", "june", "september", "november" => 30,
        else => 31,
    };
}

void main()
{
    console.printLine("{sizeOfTown(500)} {sizeOfTown(134_000)} {daysIn("june")}");
}
```
```text
village city 30
```

For an enum, better leave out the `else`. If somebody adds a value later, the compiler then shows every `switch` that does not know it yet.

```tempra
enum Event
{
    Typed(string text),
    Moved(int32 x, int32 y),
    Closed,
}

void handle(own Event event, var List<string> lines)
{
    switch (own event)
    {
        .Typed(text) => lines.add(text),
        .Moved(x, _) => { lines.shorten(cast<usize>(x)); }
        .Closed => return,
    }
}
```

The names in a case borrow the data. With `switch (own value)`, the cases take it over.

#### Conditions of cases

An `if` behind the patterns asks for more, and can use their names. If the condition is false, the next cases get their turn:

```tempra
import std.console;

enum Shape
{
    Circle(float64 radius),
    Box(int32 width, int32 height),
}

str nameOf(Shape shape)
{
    return switch (shape)
    {
        .Box(width, height) if (width == height) => "square",
        .Box => "box",
        .Circle(radius) if (radius in 0..1) => "dot",
        .Circle => "circle",
    };
}

void main()
{
    console.printLine("{nameOf(.Box(2, 2))} {nameOf(.Box(2, 3))} {nameOf(.Circle(0.5))} {nameOf(.Circle(3))}");
}
```
```text
square box dot circle
```

- A condition only looks. What it is asked about cannot change, move or end in it, also not in a function that it calls.
- With `switch (own value)`, the data moves into the names after the condition has been true. In the condition itself, they borrow it, so a case that does not fit leaves the value whole for the next one.
- A case with a condition does not count for the question whether every value has one, because nobody knows whether the condition holds.
- `else` cannot have one.

#### Patterns in patterns

Where the data of a value is an enum, a pattern can stand in place of a name, as deep as needed. It also looks behind an `own *T` or a `*T`, but not behind an optional, which may be null.

```tempra
import std.console;

enum Expression
{
    Number(int64 value),
    Negative(own *Expression inner),
    Sum(own *Expression left, own *Expression right),
}

/// Leaves out what makes no difference.
own *Expression simpler(own *Expression whole)
{
    return switch (own *whole)
    {
        .Negative(.Negative(inner)) => simpler(inner),
        .Negative(inner) => new Expression(.Negative(simpler(inner))),
        .Sum(left, .Number(value)) if (value == 0) => simpler(left),
        .Sum(left, right) => new Expression(.Sum(simpler(left), simpler(right))),
        .Number(value) => new Expression(.Number(value)),
    };
}

void show(Expression whole)
{
    switch (whole)
    {
        .Number(value) => console.print("{value}"),
        .Negative(inner) => { console.print("-"); show(*inner); }
        .Sum(left, right) => { show(*left); console.print(" + "); show(*right); }
    }
}

void main()
{
    own *Expression five = new Expression(.Number(5));
    own *Expression twice = new Expression(.Negative(new Expression(.Negative(five))));
    show(*simpler(new Expression(.Sum(twice, new Expression(.Number(0))))));
    console.printLine("");
}
```
```text
5
```

The compiler knows which data is left. `.Group(.Circle)` and `.Group(.Box)` together take every `.Group` if these are all values of its data, and a case that only repeats earlier ones is an error.

### `defer` and `errdefer`

`defer` puts off a statement or a block to the end of the block around it, however that is left. `errdefer` does so only if the function ends with an error. They run in the opposite order, together with the destructors. Neither can contain a `return`, a `fail` or a `try`.

```tempra
import std.console;

enum JobError
{
    Broken,
}

JobError!void job(bool works)
{
    console.print("start ");
    defer console.printLine("end");
    errdefer console.print("undo ");
    if (!works)
    {
        fail .Broken;
    }
    console.print("done ");
}

void main()
{
    job(true) catch (_) {}
    job(false) catch (_) {}
}
```
```text
start done end
start undo end
```

What Tempra makes itself cleans up after itself, so `defer` is mostly for functions of C, such as `defer unsafe c.free(memory);`.

## Functions

```tempra
/// How far something falls in some seconds.
float64 distanceAfter(float64 seconds, float64 gravity = 9.81)
{
    return gravity * seconds * seconds / 2;
}
```

A function with a single value can be written in one line, with `=>` in place of the braces and the `return`. This works for functions, methods and operators, and there can also be a call or an assignment that gives nothing:

```tempra
int32 twice(int32 number) => number * 2;

struct Counter
{
    int32 count = 0;

    public bool isAbove(int32 limit) => count > limit;
    public void set(int32 number) var => count = number;
}
```

It means the same as the long form, and everything else about functions counts for it as well. Constructors and destructors always have braces.

The type of the result stands in front of the name. A function that is not `void` has to end with a `return`, a `fail` or something that never comes back, on every way.

The order of functions in a file does not matter. They can call themselves and each other.

### Parameters

| Written | In the function | At the call |
|---|---|---|
| `T name` | Can be read | `f(value)` |
| `var T name` | Can be changed, and the caller sees that | `f(var place)` |
| `own T name` | Belongs to the function | `f(value)`. The variable cannot be used afterwards |

A parameter itself never changes, unless it has `var`. Reading does not copy: the compiler passes small values as they are, and large ones by their address.

```tempra
import std.console;

struct Basket
{
    List<string> things = [];
}

/// Reads.
usize countOf(Basket basket)
{
    return basket.things.length;
}

/// Changes. The caller writes 'var' as well, so that everybody sees it.
void fill(var Basket basket, own string thing)
{
    basket.things.add(thing);
}

/// Takes it. The basket is gone for the caller.
List<string> empty(own Basket basket)
{
    return basket.things;
}

void main()
{
    var basket = Basket {};
    fill(var basket, "bread");
    fill(var basket, string("tea"));
    console.printLine("{countOf(basket)}");
    val things = empty(basket);
    console.printLine("{things.join(", ")}");
    val count = countOf(basket); // Error: 'basket' was moved.
}
```

Which one to take? The plain one, as long as it works. `var` if the point of the function is to change something. `own` if the value goes into a field, a list or another thread, because then nothing has to be copied.

`own` in front of `*`, `[]` or a function type belongs to the type, and such a parameter is always taken over: `own *Node node`.

Parameters at the end can have a default. It is a constant. The call leaves out as many as it wants from the end.

An argument can have the name of its parameter. This says what a number or a `true` is for, and it can leave out defaults in the middle:

```tempra
import std.console;

void openWindow(str title, int32 width = 640, int32 height = 480, bool isFullScreen = false)
{
    console.printLine("{title}: {width} x {height}, {isFullScreen}");
}

void main()
{
    openWindow("Bricks");
    openWindow("Bricks", isFullScreen = true);
    openWindow("Bricks", width = 800, height = 600);
}
```
```text
Bricks: 640 x 480, false
Bricks: 640 x 480, true
Bricks: 800 x 600, false
```

- Arguments with names come after those without.
- They stay in the order of the parameters, so that every call of a function reads the same.
- Functions, methods, constructors and [values of an enum](#enums) can have them. A function in a variable cannot, because its type has no names.
- Whoever renames a parameter changes these calls as well. Your editor does that for you.

If many calls need the same settings, a struct with defaults keeps them together:

```tempra
import std.console;

struct Style
{
    usize width = 10;
    bool dots = true;
    bool right = false;
}

void show(str text, Style style = Style {})
{
    val gap = (if (style.dots) "." else " ").repeat(style.width - min(text.length, style.width));
    if (style.right)
    {
        console.printLine("{gap}{text}");
    }
    else
    {
        console.printLine("{text}{gap}");
    }
}

void main()
{
    show("tea");
    show("tea", Style { width = 6, right = true });
}
```
```text
tea.......
...tea
```

### Results that point somewhere

If a result is borrowed, such as a `*T`, a slice or a `str`, the compiler has to know from what. With one borrowed parameter, or in a method, that is clear. Otherwise, `from` says it:

```tempra
str longer(str a, str b) from a, b
{
    return if (a.length >= b.length) a else b;
}

struct Names
{
    List<string> all = [];

    ?*string first()
    {
        return all.first(); // It points into the struct.
    }

    str pick(str other) from this, other
    {
        return if (all.length > 0) all[0] else other;
    }
}
```

The caller then cannot change or end these values as long as the result is used.

### Overloads

Functions in one module can have the same name if the types of their parameters differ. The one that fits best is called: first one that takes exactly these types, then one that needs a conversion, and one that says more about its parameters before one that says less. If two fit equally well, the call is an error. The type of the result does not count.

Where a [short function](#short-functions) writes the types of its parameters, its `var` and `own` count too: `(var int32 a) => { a += 1; }` only goes to a function that wants a `void(var int32)`.

### Functions like methods

With `this` in front of its first parameter, a function can be called on a value:

```tempra
?usize placeOf(this str text, char8 letter)
{
    for (i, each in text)
    {
        if (each == letter)
        {
            return i;
        }
    }
    return null;
}

void show()
{
    val place = "tempra".placeOf('p') ?? 0;
}
```

A method of the type wins over such a function, then one that is made for exactly this type, then one in the same file, then one that is imported. `this var` can change the value, and no `var` is written at the call, as for a method.

### `main`

A program starts with `main`. It has one of these forms:

- `void main()`
- `int32 main()`, which gives the exit code
- `!void main()` or `!int32 main()`, which can fail. Then the program prints the error and ends with the code 1
- Each of them with a parameter `[]string arguments`, for what stands behind the name of the program where it was started

```tempra
import std.console;

int32 main([]string arguments)
{
    if (arguments.length != 2)
    {
        console.printErrorLine("Write two numbers, such as: add 3 4");
        return 1;
    }
    val a = arguments[0].parse<int32>() catch (_) 0;
    val b = arguments[1].parse<int32>() catch (_) 0;
    console.printLine("{a + b}");
    return 0;
}
```

An exit code of 0 means that all went well. Scripts and other programs look at it. If an error leaves `!void main()`, it is written to the error output, such as `error: SystemError.NotFound`. That is enough for a tool of your own. For others, catch it and say what they can do.

## Structs

A struct is a value with fields. It has no base type, but it can have [interfaces](#interfaces).

```tempra
import std.console;

struct Person
{
    public string name;
    public int32 age = 0;
}

void main()
{
    var ada = Person { name = "Ada", age = 36 };
    ada.age += 1;
    val baby = Person { name = "Tim" };
    console.printLine("{ada.name} {ada.age}, {baby.name} {baby.age}");
}
```
```text
Ada 37, Tim 0
```

`Person { ... }` works where all fields are visible. Every field without a default needs a value. The order does not matter.

`..other` at the end takes the other fields from another value of the same type:

```tempra
import std.console;

struct Style : Cloneable
{
    int32 width = 10;
    int32 height = 10;
    string color = "black";
}

void main()
{
    val normal = Style { color = "blue" };
    val wide = Style { width = 20, ..normal.clone() };
    val red = Style { color = "red", ..normal };
    console.printLine("{wide.width} {wide.height} {wide.color}");
    console.printLine("{red.width} {red.height} {red.color}");
}
```
```text
20 10 blue
10 10 red
```

- The defaults of the fields do not count then.
- Fields that cannot be copied move out of the other value, and it is not whole anymore after that. Those that have a new value stay where they are, as `normal.color` does here. A value that is only borrowed needs a [`clone()`](#copies-on-request).
- As with taking a struct apart, all fields have to be visible, and a struct with a destructor stays in one piece.

If a variable has the same name as the field, the name alone is enough. And a struct can be taken apart into variables:

```tempra
import std.console;

struct Point
{
    int32 x;
    int32 y;
}

Point middle(Point a, Point b)
{
    val x = (a.x + b.x) / 2;
    val y = (a.y + b.y) / 2;
    return Point { x, y };
}

void main()
{
    val (x, y) = middle(Point { x = 0, y = 4 }, Point { x = 10, y = 6 });
    console.printLine("{x} {y}");
    var (left, _) = Point { x = 3, y = 0 };
    left += 1;
    console.printLine("{left}");
}
```
```text
5 5
4
```

- The names between the parentheses stand for the fields in the order in which these are declared. There is one for each field, and `_` for those that are not needed.
- They can be any names, but the name of a field works only at its own place. `val (y, x) = point;` is an error, because it would swap them.
- Fields that cannot be copied move out of a variable, as with `val name = person.name;`.
- All fields have to be visible, and a struct with a destructor stays in one piece.

A struct is a good start for everything that belongs together. Take a [class](#classes) only if several types share a base, or if an object must stay in one place.

| | `struct` | `class` |
|---|---|---|
| Lives | Where the variable, field or item is | In memory of its own |
| Is made with | `Person { ... }` or `Person(...)` | `new Person(...)` |
| Is held as | `Person` | `own *Person` |
| Can move and be copied | Yes, copied only if all of its parts can be | No |
| Can have a base class | No | Yes |
| Can have interfaces | Yes | Yes |

### Types that are known

Where the surroundings say which type is needed, a `.` can stand for its name, as with the values of an [enum](#enums). `.{ ... }` gives the fields, and `.( ... )` calls a constructor:

```tempra
import std.console;

struct Point : Formattable
{
    int32 x = 0;
    int32 y = 0;
}

struct Size
{
    int32 width;
    int32 height;

    this(int32 width, int32 height) { this.width = width; this.height = height; }
}

Point middleOf(Size size)
{
    return .{ x = size.width / 2, y = size.height / 2 };
}

void main()
{
    List<Point> path = [.{ x = 1 }, .{ x = 5, y = 5 }, middleOf(.(40, 30))];
    for (point in path)
    {
        console.printLine("{point}");
    }
    own *Size kept = new .(3, 4);
    console.printLine("{kept.width} {path[0] == .{ x = 1 }}");
}
```
```text
Point { x = 1, y = 0 }
Point { x = 5, y = 5 }
Point { x = 20, y = 15 }
3 true
```

- The type is known from a variable or a field whose type is written, a parameter, the result of the function, the items of a list or map, the data of an enum, and the other side of a comparison or calculation.
- Behind `val`, nothing says what it is: `val point = .{ x = 1 };` is an error.
- `new .(...)` makes exactly the type that is written. For an `own *Animal` that is an `Animal`, and never something built on it. For an abstract class or an interface, write the name.
- If a function has several overloads that could take it, write the name as well.

`Point { x = 1 }` means the same, and stays the better choice where a reader would have to look up what the `.` stands for.

### Fields

Without a word in front, only the same file can use a field, a method, or anything else. These words open it:

| Word | Who can use it |
|---|---|
| none | The same file. There is no `private` |
| `internal` | The same project |
| `protected` | The class and those built on it |
| `public` | Everyone |

Leave the word away as long as you can. What only one file uses can be changed at any time, and what is `public` is a promise to others. A common form is a private field with a computed value for all: `int32 count = 0;` and `public int32 total => count;`.

`public` and `internal` can also stand in front of braces. Then they count for each declaration in there:

```tempra
public
{
    int32 mostPlayers = 4;

    struct Player
    {
        public
        {
            string name;
            int32 points = 0;

            this(str name) { this.name = string(name); }

            bool isAhead(Player other) { return points > other.points; }
        }

        int32 secret = 7; // Only for this file.
    }
}
```

Such a block changes nothing else: its names are used as if the braces were not there. It can be in a file, in a struct, a class, a union, or behind the values of an enum, and also in or around an `extern "C"` block. What is in a type needs a block of its own, as in `Player`. Another `public` or `internal` in a block is an error, and so is a `test`, which nobody else could use.

A default is a constant, and it cannot own memory: `List<string> all = [];` is fine because an empty list has none, but `[string("a")]` is not. Give such a field its value in a constructor. Fields that are borrowed pointers need a [`ref struct`](#ref-struct).

### Methods

```tempra
struct Counter
{
    int32 count = 0;

    /// A computed value. It reads like a field.
    public bool isZero => count == 0;

    public int32 doubled()
    {
        return count * 2;
    }

    public void increase() var
    {
        count += 1;
    }

    public int32 finish() own
    {
        return count;
    }

    public static Counter startingAt(int32 count)
    {
        return Counter { count = count };
    }
}

void use()
{
    var counter = Counter.startingAt(3);
    counter.increase();
    val last = counter.finish();
}
```

What stands behind the parentheses says what the method does with the value: nothing means that it reads it, `var` that it can change it, and `own` that it uses it up. `this` is the value itself. It can be left out in front of fields and methods, unless a parameter has the same name.

| Written | `this` is | Can be called on |
|---|---|---|
| `f()` | Borrowed to read | Everything |
| `f() var` | Borrowed to change | A `var`, a `*var T`, and a parameter with `var` |
| `f() own` | Owned | Something that you own. It is gone then |
| `static f()` | Not there | The type: `Counter.f()` |

A method that forgets the `var` gets an error at the place where it changes something, and a `val` whose method needs `var` gets one at the call.

A method with `own` can end the value without its destructor, with `discard this;`. That is for methods such as `close`, which do what the destructor would do and can report errors.

A computed value cannot be assigned to. Its body is a value or a block after `=>`.

A `static` method belongs to the type, and is called with its name.

### Constructors

A constructor has the name `this`, and is called with the name of the type. It has to give every field a value that has no default, on every way to its end. Before that, neither methods nor these fields can be used.

```tempra
import std.files;

struct Report
{
    string title;
    usize length;

    public this(str title, usize length = 0)
    {
        this.title = string(title);
        this.length = length;
    }

    /// Calls the other constructor.
    public this() : this("Untitled")
    {
    }

    /// Can fail.
    public static files.FileError!Report read(str path)
    {
        val text = try files.readText(path);
        return Report(path, text.length);
    }
}

struct Log
{
    files.File file;

    public files.FileError!this(str path)
    {
        file = try files.open(path, .Append);
    }
}

!void start()
{
    val report = Report("Plan", 3);
    val log = try Log("log.txt");
}
```

If the fields are not `public`, other files cannot make a value with braces. Then the constructor is the one place that can make sure that a value is right, and nobody gets around it. If a constructor is not enough, because there are several ways to make a value, give the ways names with `static` methods, as `read` here.

If a constructor fails, the fields that already have a value end, and the destructor does not run.

### Destructors

`~this()` runs when a value ends, and the fields end after it. It has no parameters and cannot fail. A type with a destructor is always moved and never copied, and nobody can take single fields out of it.

```tempra
import std.console;

struct Light
{
    string room;

    public this(str room)
    {
        this.room = string(room);
        console.printLine("{room} on");
    }

    ~this()
    {
        console.printLine("{room} off");
    }
}

void main()
{
    val kitchen = Light("kitchen");
    {
        val cellar = Light("cellar");
    }
    console.printLine("good night");
}
```
```text
kitchen on
cellar on
cellar off
good night
kitchen off
```

Few types need one. Texts, lists, files and pointers clean up themselves, and so does every struct made of them. A destructor is for something that the compiler does not know: memory of C, a handle of the system, or a counter that has to go down again.

### Operators of types

```tempra
struct Version : Ordered
{
    int32 major;
    int32 minor;

    public bool operator ==(Version other)
    {
        return major == other.major && minor == other.minor;
    }

    public Order operator <=>(Version other)
    {
        val first = compare(major, other.major);
        return if (first == .Equal) compare(minor, other.minor) else first;
    }

    public Version operator +(int32 steps)
    {
        return Version { major = major, minor = minor + steps };
    }
}

void use()
{
    val version = Version { major = 1, minor = 2 };
    val isNewer = version + 1 > version;
}
```

These can be defined: `+` `-` `*` `/` `%` `&` `|` `^` `~` `<<` `>>` `==` `<=>` and `[]`. `!=` comes from `==`, and `<`, `<=`, `>` and `>=` from `<=>`. `+=` and the like come from `+`. An operator that is used in the other direction, as in `2 * vector`, does not exist unless the type on the left has it.

Define an operator only if everyone would guess what it does. `+` for two amounts of money is clear, and `+` that adds a page to a book is not. A method with a name is better there.

To put a value of your own into the braces of a text, give it the interface `Formattable`:

```tempra
import std.console;

struct Money : Formattable
{
    int64 cents;

    public Money operator +(Money other)
    {
        return Money { cents = cents + other.cents };
    }

    public void format(*var TextWriter writer, FormatOptions options)
    {
        writer.write("{cents / 100}.{cents % 100:02} EUR");
    }
}

void main()
{
    val sum = Money { cents = 250 } + Money { cents = 1055 };
    console.printLine("Together {sum}");
}
```
```text
Together 13.05 EUR
```

### Structs as text

A struct that declares `Formattable` and has no method `format` gets one, which writes the name and all fields. This is good for looking into a program while you work on it:

```tempra
import std.console;

struct Point : Formattable
{
    float64 x;
    float64 y;
}

struct Player : Formattable
{
    string name;
    Point place;
    List<int32> points = [];
    ?int32 rank = null;
}

void main()
{
    val player = Player { name = "Ada", place = Point { x = 1, y = 2.345 }, points = [3, 5] };
    console.printLine("{player}");
    console.printLine("{player.place:.1}");
}
```
```text
Player { name = "Ada", place = Point { x = 1.0, y = 2.345 }, points = [3, 5], rank = null }
Point { x = 1.0, y = 2.3 }
```

The fields can be numbers, characters, `bool`, texts, everything with `Formattable`, and optionals, arrays, slices, lists, sets, maps and `own` pointers of these. A precision, `x` and `b` are for the numbers in it. It writes private fields too, so do not ask for it if one of them is a secret.

An enum with data gets a text in the same way:

```tempra
import std.console;

enum Shape : Formattable
{
    Circle(float64 radius),
    Box(int32 width, int32 height),
    Empty,
}

void main()
{
    List<Shape> shapes = [.Circle(1.5), .Box(3, 4), .Empty];
    console.printLine("{shapes[0]} {shapes[1]} {shapes[2]}");
}
```
```text
Circle(radius = 1.5) Box(width = 3, height = 4) Empty
```

### Copies on request

A value that owns something is never copied by accident. Where a copy is wanted, `clone()` makes one, which has everything of its own. `string`, `List`, `Map` and `Set` have it, as long as what is in them can be copied. A struct or an enum that declares `Cloneable` and has no method `clone` gets one:

```tempra
import std.console;

struct Player : Cloneable
{
    string name;
    List<int32> points = [];
    ?own *Player friend = null;
}

void main()
{
    val ada = Player { name = "Ada", points = [3, 5], friend = new Player { name = "Bob" } };
    var copy = ada.clone();
    copy.name.append("!");
    copy.points.add(8);
    console.printLine("{ada.name} {ada.points.length}, {copy.name} {copy.points.length}");
}
```
```text
Ada 2, Ada! 3
```

The fields can be everything that is copied anyway, everything with `Cloneable`, and optionals, arrays, `own` pointers and `own` slices of these. Some types have to write their own `clone`, or cannot have one, because a second value would break what the first one relies on:

- a struct with a destructor, which may close or free the same thing twice
- a `*var T` or `[]var T`, because two values could then change the same one
- raw pointers and unions, because nobody knows what is behind them
- functions with `own`, and classes, whose objects stay in one place

### Comparing structs

A struct whose fields all have `==` has it as well, without writing it, unless it has a destructor. The same is true for being a key in a map: a struct is `Hashable` if its fields are.

### `ref struct`

A struct that holds something borrowed is a `ref struct`. It cannot outlive what it points to. That makes it right for things that look at others for a while: a reader that goes over a text, an iterator, a view of a part of a picture. It costs nothing, because nothing is copied.

```tempra
ref struct Words : Iterable<str>
{
    str rest;

    public ?str next() var
    {
        val parts = rest.trimStart().cut(" ") ?? return null;
        rest = parts.after;
        return parts.before;
    }
}

ref struct View
{
    []int32 items;
}

struct Wrong
{
    str text; // Error: 'Wrong' would keep a pointer to something that it does not own.
}
```

`Words` has `next()` and the interface `Iterable<str>`, so a `for` loop can go over it. A `ref struct` cannot be in a `List` or a `Map`. If you want to collect such things, store what they point to as a `string`, or store positions.

### Layout

| Written | What it does |
|---|---|
| `struct` | The compiler orders the fields so that little space is lost |
| `extern struct` | The fields stay in order, with the gaps that C puts there |
| `packed struct` | The fields stay in order, bit by bit, without gaps. Nothing can point to them |
| `@align(16) struct` | The address is a multiple of 16 |

```tempra
packed struct Rgb565
{
    uint5 blue;
    uint6 green;
    uint5 red;
}

extern struct Vertex
{
    [3]float32 position;
    uint32 color;
}

test "sizes"
{
    expect(sizeOf<Rgb565>() == 2);
    expect(sizeOf<Vertex>() == 16);
}
```

The compiler of an ordinary `struct` may put the fields in any order, so never write one to a file as bytes, or give it to C. `extern struct` is for C, and `packed struct` for formats that count bits.

## Classes

An object of a class lives in memory of its own. It is made with `new` and used through pointers. It never moves, and is never copied.

Classes are for families of types: windows with buttons and lists in them, or the things in a game. A base class has what all of them share, and the others replace what is different about them.

```tempra
abstract class Widget
{
    protected int32 width = 0;

    public abstract str name();

    public virtual void resize(int32 newWidth) var
    {
        width = newWidth;
    }
}

open class Button : Widget
{
    string label;

    public this(str label)
    {
        this.label = string(label);
    }

    public override str name()
    {
        return "button";
    }

    public override void resize(int32 newWidth) var
    {
        base.resize(max(newWidth, 40));
    }
}

void use()
{
    var own *Widget widget = new Button("OK");
    widget.resize(10);
}
```

| Word | Meaning |
|---|---|
| `class` | Nothing can be built on it |
| `open class` | It can be a base class |
| `abstract class` | It can be a base class, and has no objects itself |
| `virtual` | A method that other classes can replace |
| `abstract` | A method without a body, which they have to replace |
| `override` | Replaces one. The word is needed |

A class has one base class at most, and any number of interfaces. A constructor runs the one of the base class first, with `: base(...)`; that can be left out if the base class needs no arguments. While a constructor of the base class runs, virtual calls reach the methods of the base class. The destructor of a class runs before that of its base class.

A class without a constructor can be made with `new Name()` if all of its fields have a default. If the base class has a constructor, the class needs one as well.

An `own *Widget` can hold any class that is built on `Widget`, so a list can have them all:

```tempra
import std.console;

abstract class Enemy
{
    protected int32 health;

    public this(int32 health)
    {
        this.health = health;
    }

    public abstract str name();

    public virtual void hit(int32 damage) var
    {
        health -= damage;
    }

    public bool isAlive => health > 0;
}

class Slime : Enemy
{
    public this() : base(5)
    {
    }

    public override str name()
    {
        return "slime";
    }
}

class Knight : Enemy
{
    public this() : base(8)
    {
    }

    public override str name()
    {
        return "knight";
    }

    /// The armor takes a part of it.
    public override void hit(int32 damage) var
    {
        base.hit(damage - 2);
    }
}

void main()
{
    var List<own *Enemy> enemies = [];
    enemies.add(new Slime());
    enemies.add(new Knight());
    for (var enemy in enemies)
    {
        enemy.hit(6);
        console.printLine("{enemy.name()}: {if (enemy.isAlive) "still there" else "gone"}");
    }
}
```
```text
slime: gone
knight: still there
```

If you want to know which class an object has, that is mostly a sign that a virtual method is missing. If there is a fixed set of kinds, an [enum with data](#enums) is simpler than classes, and the compiler checks that every `switch` knows all of them.

## Enums

An enum has one of several values. Each can carry data.

```tempra
enum Color : uint8
{
    Red = 1,
    Green,
    Blue = 10,

    public bool isWarm()
    {
        return this == .Red;
    }
}

enum Token
{
    Number(int64 value),
    Word(string text),
    End,
}

test "colors"
{
    expect(cast<uint8>(Color.Green) == 2);
    expect(cast<Color>(10) == .Blue);
    expect(Color.Red.isWarm());
}
```

- The type after the `:` is the one of the numbers. Without it, the smallest that fits is used.
- `Color.Red` can be written as `.Red` where the type is known.
- Methods follow after the values and a comma.
- `cast` turns a number into an enum without data, and stops the program if no value has it.
- In a text, an enum without data stands for its name. One with data [can have a text](#structs-as-text) as well.

An enum with data says that a value is one of several things, and what belongs to each. It takes the place of a struct with fields that are only sometimes used:

```tempra
import std.console;

enum Payment
{
    Cash,
    Card(string number),
    Transfer(string account, int32 days),

    public string describe()
    {
        return switch (this)
        {
            .Cash => "in cash",
            .Card(number) => "card ending in {number[number.length - 4..]}",
            .Transfer(account, days) => "from {account} within {days} days",
        };
    }
}

void main()
{
    val payments = [Payment.Cash, .Card("1234567890"), .Transfer("Ada", 14)];
    for (payment in payments)
    {
        console.printLine(payment.describe());
    }
    if (payments[0] == .Cash)
    {
        console.printLine("Do not forget the change.");
    }
}
```
```text
in cash
card ending in 7890
from Ada within 14 days
Do not forget the change.
```

To look for one of the values only, `if (payment is .Card(number))` is shorter than a `switch`. See [`is`](#is).

The data can be given with its names, in the same order: `Payment.Transfer(account = "Ada", days = 14)`. As with the [arguments of functions](#parameters), those with a name come last.

An enum takes as much space as its largest value, and a little to say which one it is. A value that contains another one of the same enum needs a pointer in between: `Sum(own *Expression left, own *Expression right)`. The [spreadsheet tutorial](tutorials/06-spreadsheet.md) builds a calculator that way.

## Interfaces

An interface lists what a type has to have: methods, computed values and operators. A method can have a body, which types get that do not have their own.

```tempra
interface Shape
{
    float64 area;

    str name()
    {
        return "shape";
    }
}

struct Square : Shape
{
    float64 side;

    public float64 area => side * side;
}

float64 twiceTheArea(*Shape shape)
{
    return shape.area * 2;
}

float64 sumOf<S : Shape>([]S shapes)
{
    var sum = 0.0;
    for (shape in shapes)
    {
        sum += shape.area;
    }
    return sum;
}

void use()
{
    val square = Square { side = 2 };
    val a = twiceTheArea(&square);
    val b = sumOf([square]);
}
```

A type names its interfaces after a `:`. There are two ways to use them:

- `*Shape`, `*var Shape` and `own *Shape` are pointers to any type that has the interface. The method is found while the program runs.
- `<S : Shape>` makes a function for each type. The method is known while compiling.

| | `*Shape` | `<S : Shape>` |
|---|---|---|
| Different types in one list | Yes, as `List<own *Shape>` | No, all are the same `S` |
| Speed | A call through a table | As fast as a direct call |
| Size of the program | One function | One function for each type |

Take the pointer if the types are mixed, and the generic one for everything else. Do not write an interface before there are two types that need it.

A type gets the body that stands in the interface, unless it has its own:

```tempra
import std.console;

interface Animal
{
    str name;

    str sound();

    void greet()
    {
        console.printLine("The {name} says {sound()}.");
    }
}

struct Dog : Animal
{
    public str name => "dog";

    public str sound()
    {
        return "woof";
    }
}

struct Cat : Animal
{
    public str name => "cat";

    public str sound()
    {
        return "meow";
    }

    public void greet()
    {
        console.printLine("The cat looks away.");
    }
}

void main()
{
    var List<own *Animal> animals = [];
    animals.add(new Dog {});
    animals.add(new Cat {});
    for (animal in animals)
    {
        animal.greet();
    }
}
```
```text
The dog says woof.
The cat looks away.
```

In an interface, `Self` is the type that has it.

These interfaces of the [core library](library/core.basics.md) mean something to the language:

| Interface | What it gives |
|---|---|
| `Iterable<T>` | A `for` loop calls `next()` until it gives null |
| `Sequence<T>`, `VarSequence<T>` | Indexes, slices and loops, and everything that works on slices |
| `Formattable` | The value can stand in the braces of a text |
| `Ordered` | `<` and the like, with `operator <=>` |
| `Equatable`, `Hashable` | `==`, and keys of a map. Most types have both by themselves |
| `Cloneable` | `clone()` makes [a copy](#copies-on-request) |
| `Copyable` | Whether the value is copied. The compiler knows that by itself |
| `Sendable`, `ThreadSafe` | What [threads](#threads) can do with it |
| `Owned` | It points to nothing that belongs to someone else, so it can be kept for any time |

## Unions

The fields of a union share the same bytes. Nobody knows which one is there, so reading one is `unsafe`. An `enum` with data is the safe way.

```tempra
union Bits
{
    float32 number;
    uint32 bits;
}

uint32 bitsOf(float32 number)
{
    val shared = Bits { number = number };
    return unsafe shared.bits;
}
```

## Other names for types

`type Names = List<string>;` is a second name for a type, and not a new type. It can have parameters: `type Table<T> = Map<string, List<T>>;`.

So it saves writing, but it does not protect you: with `type Meters = float64;` and `type Seconds = float64;`, nothing stops you from adding both. For that, make a struct with one field. It takes no more space than the field.

## Errors

A function that can fail has the type `E!T`, where `E` is an enum. `!T` collects all errors that can happen in it.

| Written | What it does |
|---|---|
| `fail .NotFound;` | Leaves the function with an error |
| `try f()` | The result, or leaves the function with the same error |
| `f() catch (e) value` | The result, or this value |
| `f() catch (e) return` | The result, or a jump. `fail`, `break` and `continue` work too |
| `f() catch (e) { ... }` | The result, or the block. If the result is used, the block has to end with a jump |

`e` is the name of the error in the part behind it. `_` leaves it out. As a statement of its own, `f() catch (e) { ... }` needs no semicolon after the brace, and as a value it does.

```tempra
enum ParseError
{
    Empty,
    Wrong(usize position),
}

ParseError!int32 digitOf(str text)
{
    if (text.length == 0)
    {
        fail .Empty;
    }
    if (!text[0].isDigit())
    {
        fail .Wrong(0);
    }
    return cast<int32>(text[0]) - cast<int32>('0');
}

!int32 sumOf(str a, str b)
{
    return try digitOf(a) + try digitOf(b);
}

void use()
{
    val zero = digitOf("x") catch (_) 0;
    val sum = sumOf("1", "") catch (error)
    {
        switch (error)
        {
            .Empty => return,
            .Wrong(position) => return,
        }
    };
    digitOf("5"); // Error: This call can fail, but its error is not handled.
}
```

An error can be passed on with `try` if the function has the same error type, or `!T`. An error of a `!T` can be told apart in a `switch` like that of any enum.

`return f();` does not pass an error on if `f` has another error type. Write `return try f();`.

What to do with an error depends on who can do something about it:

| Where | What fits |
|---|---|
| Deep in the program | `try`, because the caller knows more |
| Where another value is as good | `catch (_) value`, such as 0 or an empty text |
| In a loop over many things | `catch (error) { ...; continue; }`, so that one bad file does not end it all |
| In `main` | A message that says what happened and what helps, and an exit code that is not 0 |

If the error is of another module, and your own callers should not need to know that module, turn it into one of yours:

```tempra
import std.console;
import std.files;

enum SettingsError
{
    Missing,
    NotReadable,
    BadLine(usize number),
}

SettingsError!Map<string, string> readSettings(str path)
{
    val text = files.readText(path) catch (error)
    {
        fail switch (error)
        {
            .NotFound => .Missing,
            else => .NotReadable,
        };
    };
    var settings = Map<string, string>();
    var usize number = 0;
    for (line in text.lines())
    {
        number += 1;
        val parts = line.cut("=") ?? fail .BadLine(number);
        settings.set(string(parts.before.trim()), string(parts.after.trim()));
    }
    return settings;
}

void main()
{
    val settings = readSettings("no such file") catch (error)
    {
        switch (error)
        {
            .Missing => console.printLine("There are no settings yet."),
            .NotReadable => console.printLine("The settings cannot be read."),
            .BadLine(number) => console.printLine("Line {number} has no '='."),
        }
        return;
    };
    console.printLine("{settings.length} settings");
}
```
```text
There are no settings yet.
```

An error costs no more than any other result. There are no exceptions that jump over functions, so every place where a function can end early is visible, as a `try`, `fail` or `return`.

`fail`, `try` and `catch` are for what can go wrong in a correct program. For mistakes in the program there is `panic`.

## Ownership

Every value has one owner: a variable, a field, an item of a list, or a function that got it. When the owner ends, the value ends, and its memory is free again. All others can only borrow it. These two rules are all it takes, and the compiler checks them. So there is no garbage collector, no `free`, and no pointer to something that is gone.

### Moving

A value belongs to one variable, field, item or function at a time. Giving it to another one moves it, and the old place cannot be used until it gets a new value.

Some types are copied instead: numbers, `bool`, characters, enums and structs that have only such parts and no destructor, borrowed pointers to read, and `str`. The interface `Copyable` stands for them.

```tempra
val first = string("Ada");
val second = first;          // Moved.
val third = second.clone();  // Copied.
val length = first.length;   // Error: 'first' was moved.
```

A `List`, a `Map` and your own types have no `clone()`. A copy of a list whose items can be copied is `items.toList()`, also for a slice. For a list of texts, or for a struct with such parts, write a loop or a method that says what a copy is. That is seldom needed: most functions only read, and borrow.

- A field can be moved out of a local struct that has no destructor. Then the rest can still be used, but not the whole.
- An item cannot be moved out of a list or a slice with an index. `list.removeAt(i)` does that, and `exchange(var list[i], other)` puts something else in its place.
- What a loop does over and over can only move what it makes itself.
- If a value moves only on one side of an `if`, it is gone after both.

### Borrowing

A pointer, a slice, a `str` or a `ref struct` borrows what it points to. A borrow lasts until it is used for the last time. Meanwhile:

- A value that is borrowed to read can be read by all, and nobody can change, move or end it.
- A value that is borrowed to change can be used by nobody else.
- What it points to has to exist at least as long.
- What is reached through a pointer that can only read can only be read, even if there is a `*var T` on the way.

```tempra
var List<int32> numbers = [1, 2, 3];
val first = &numbers[0];
val sum = *first + numbers[1];
numbers.clear(); // Error: 'numbers' cannot be changed here, because it is borrowed.
val again = *first;
```

Why is that an error? `first` points into the memory of the list, and `clear` could free it. In other languages, `again` would then be any number, or the program would crash later at another place. The usual ways out:

| What you want | What helps |
|---|---|
| Change a value and go on with what you read from it | Copy the small part first: `val first = numbers[0];` |
| Use a borrow and change the value after it | Move the change below the last use |
| Change a list while you go over it | Collect what to do in a second list, or `removeWhere` |
| Refer to an item of a list for a long time | Store its index or a key, not a pointer |
| Return something that the function has made | Return the value itself, a `string` and not a `str` |
| Keep a parameter in a field | `own` in front of the parameter |
| Share a value with several owners | Let one of them own it, and give the others a pointer for a while |

The compiler checks each function alone, and looks only at the declarations of others. That is why some of them need a [`from`](#results-that-point-somewhere). A value cannot hold a pointer into itself, because it may move.

A function that keeps a borrowed parameter in another one, such as `void keep(*T value) var` of a `ref struct`, ties both together: the value has to live as long as what keeps it.

### When things end

Local values end at the end of their block, the last one first. A value that nobody has ends at the end of the statement. The old value of a variable ends when it gets a new one. The items of a list end from the first to the last, and the fields of a struct after its destructor.

```tempra
import std.console;

struct Guest
{
    string name;

    ~this()
    {
        console.print("{name} leaves. ");
    }
}

Guest invite(str name)
{
    return Guest { name = string(name) };
}

void main()
{
    val ada = invite("Ada");
    var tim = invite("Tim");
    _ = invite("Bo");            // Nobody has Bo.
    tim = invite("Mia");         // Tim ends here.
    console.print("Good night. ");
}
```
```text
Bo leaves. Tim leaves. Good night. Mia leaves. Ada leaves. 
```

So the moment is always known. A file is closed and a lock is open again at the end of the block, and not some time later. If something should end earlier, put it into a block of its own.

## Generic code

Generic code works for many types, and is written once. `List<T>` is generic: `T` stands for the type of the items. Your own functions, structs, classes, enums and interfaces can do the same.

```tempra
struct Stack<T>
{
    List<T> items = [];

    public void push(own T item) var
    {
        items.add(item);
    }

    public ?T pop() var
    {
        return items.removeLast();
    }
}

T smaller<T : Ordered + Copyable>(T first, T second)
{
    return if (second < first) second else first;
}

struct Grid<T : Copyable, usize width, usize height>
{
    [width * height]T cells;
}

void use()
{
    var stack = Stack<string> {};
    stack.push("a");
    val least = smaller(3, 4);
    val same = smaller<int64>(3, 4);
    val grid = Grid<uint8, 3, 2> { cells = [0; 6] };
}
```

- A parameter is a type, with the interfaces that it needs, or a value with its type.
- The code can only do what the interfaces allow. It is checked once, where it is written. So a mistake in it shows up there, and not in the code that uses it.
- A parameter can have a default: `struct Ring<T, usize size = 16>`. `Ring<int32>` is then the same as `Ring<int32, 16>`. All parameters behind it need one too, and it can use those in front of it, as in `struct Pair<A, B = A>`. In a function, what the values tell comes first. The default has to fulfil the interfaces that the parameter asks for.
- The arguments of a function can be left out if the values tell them. The type that the result is needed as counts as well.
- Each set of arguments makes code of its own.
- `comptime if` can ask what a type is, and only the side that counts is compiled.

These are the interfaces that generic code needs most:

| What the code does with a `T` | What `T` needs |
|---|---|
| Moves it, stores it, borrows it | Nothing |
| Uses it twice, or takes it out of a slice | `Copyable` |
| `a == b` | `Equatable` |
| `a < b`, `min`, `max`, sorting | `Ordered` |
| A key in a `Map` or an item in a `Set` | `Hashable` |
| Writes it in a text | `Formattable` |
| Gives it to another thread | `Sendable` |

A function can be a parameter, too. That is often better than an interface, because the caller can say what to do right there:

```tempra
import std.console;

List<R> changed<T, R>([]T items, R(T) change)
{
    var List<R> result = [];
    for (item in items)
    {
        result.add(change(item));
    }
    return result;
}

void main()
{
    List<int32> numbers = [1, 2, 3];
    val texts = changed(numbers, (number) => "<{number}>");
    console.printLine(texts.join(" "));
}
```
```text
<1> <2> <3>
```

If the compiler cannot tell what a parameter stands for, write it: `changed<int32, string>([1, 2], ...)`. That happens where the argument is a list in brackets, which has no type of its own yet.

`a < b > (c)` is read as generic arguments if one of `( ) . , ; ] }` follows after the `>`. Parentheses make it a comparison.

## Code at compile time

Tempra can run ordinary code while it compiles. What comes out is a constant in the program. That is good for tables, for checking that a constant is right, and for code that depends on a type or on the system. There is no other language for it, and no macros.

### `comptime`

| Written | What it does |
|---|---|
| `comptime val x = f();` | A constant. Everything in it is worked out while compiling |
| `comptime f()` | The same for a part of an expression |
| `comptime if (...)` | Only one side is compiled |
| `comptime for (x in ...)` | The body is repeated for each item, and each time it can have other types |
| `comptime { ... }` | Outside of functions: runs once while compiling, for example to check something |

Ordinary functions can run there, with loops, lists and errors. They cannot call C, read files or ask for the time. `embed("logo.png")` gives the bytes of a file. A check that fails, such as a `panic`, is an error of the compiler. `compileError("...")` is one as soon as it is compiled, so it belongs into a `comptime if`. After 100 million steps the compiler gives up, unless the function has a larger `@stepLimit`.

```tempra
[16]int32 squares()
{
    var [16]int32 result = [0; 16];
    for (i, var each in result)
    {
        each = cast<int32>(i * i);
    }
    return result;
}

val table = squares();

comptime
{
    if (table[3] != 9)
    {
        panic("the table is wrong");
    }
}
```

### Asking about types

`typeInfo<T>()` describes a type: its [kind, name, size, fields and variants](library/core.basics.md#typeinfo). In a `comptime for` over the fields, `field.of(&value)` is a pointer to the field, and `field.Type` its type:

```tempra
import std.console;

struct Player
{
    public string name;
    public int32 score;
}

void show<T>(*T value)
{
    comptime for (field in typeInfo<T>().fields)
    {
        console.printLine("{field.name} = {*field.of(value)}");
    }
}

void main()
{
    val player = Player { name = "Ada", score = 12 };
    show(&player);
}
```
```text
name = Ada
score = 12
```

This is how [`std.json`](library/std.json.md) reads and writes any struct without a line of code for it. The loop is gone in the finished program: it has one `printLine` for each field.

### The target

`target` says what the program is built for: `target.system`, `target.architecture`, `target.optimization`, `target.isAndroid`, `target.isProgram` and `target.checksOverflow`.

```tempra
str lineEnd()
{
    comptime if (target.system == .Windows)
    {
        return "\r\n";
    }
    return "\n";
}
```

## Threads

The functions for threads are in [`std.threads`](library/std.threads.md), and the compiler keeps them safe:

- Only values of a `Sendable` type can go to another thread. All types are, whose parts are. Raw pointers are not.
- Only a value of a `ThreadSafe` type, such as `Atomic` and `Locked`, can be changed by several threads.
- A function that outlives its caller has to own what it uses.

```tempra
import std.atomics;
import std.console;
import std.threads;

void main()
{
    val words = ["tea", "bread", "milk", "salt"];
    val longOnes = atomics.Atomic<int32>(0);
    val lengths = threads.Locked<List<usize>>([]);
    threads.forEach(words, (word) =>
    {
        if (word.length > 3)
        {
            longOnes.add(1);
        }
        lengths.use((all) => all.add(word.length));
    });
    console.printLine("{longOnes.load()} of {lengths.get((all) => all.length)}");
}
```
```text
3 of 4
```

| You want to | Take |
|---|---|
| Do the same with many things, and wait for all | `threads.forEach`, `threads.changeEach`, `threads.forEachIndex` |
| Do two things at once, and wait for both | `threads.together` |
| Work out one value while you do something else | `threads.compute` |
| Count something from many threads | `atomics.Atomic` |
| Change a list, a map or a text from many threads | `threads.Locked` |
| Hand over work, one piece after the other | `threads.Queue` |

The threads of `forEach`, `changeEach` and `forEachIndex` stay for the next call and sleep until then, so these are also good for work that comes many times in a second, such as in a game. Short work is handed out many items at once, and long work one by one. No item may wait for another one, because the same thread may have to do both. In a library, each call starts new threads, because a program can unload the library.

Threads help where the work takes longer than waking them, which is some 10 to 100 microseconds, and where each part can be done alone. Often it is best to let each part work out its own result, and to put the results together at the end. The [tutorial about duplicate files](tutorials/07-find-duplicates.md) does so, and measures what it brings.

If you write `count += 1` for an ordinary variable in there, the compiler says that several threads run this function at once. In many languages, that would be a wrong number every now and then.

A type that has a raw pointer and takes care of it can say `struct Handle : unsafe Sendable`. In your own functions, a parameter with `@sendable` is a function that another thread may call, and one with `@shared` may be called by several at once.

## Unsafe code

The compiler can check almost everything, but not what C code does, or what an address leads to that came from somewhere else. For that there is `unsafe`. It says: I have checked this myself. Most programs never need it.

`unsafe` stands in front of an expression or a block. It allows these things, and nothing else changes:

- reading or changing through a raw pointer
- calling a function that is marked `unsafe`, or one from C
- reading a field of a `union`
- using a global variable with `var`
- [assembly](#assembly)
- built-in functions such as `offset` and `sliceFrom`

A function with `unsafe` in front of its type can only be called in `unsafe` code. Its body is checked like any other, so it needs `unsafe` as well where it does such things. Its comment should say what the caller has to take care of. A function with an `unsafe` block inside, but not in front, promises that it is right for all arguments.

Keep these places small, and put them behind a safe function or struct. Then there is one page to check if something goes wrong, and everyone else cannot do anything wrong with it. The [tutorial about libraries](tutorials/08-make-a-library.md) and the one about [the preview](tutorials/09-preview-in-the-browser.md) show how others use what you have made.

### Raw pointers

`raw *T` is an address, as in C. It becomes one from any pointer by itself. `raw *T` is not null, and `?raw *T` may be. `raw *void` leads to something unknown.

```tempra
unsafe int32 sumOf(raw *int32 numbers, usize count)
{
    var sum = 0;
    for (i in 0..count)
    {
        sum += unsafe *offset(numbers, i);
    }
    return sum;
}

void use()
{
    val numbers = [1, 2, 3];
    val sum = unsafe sumOf(numbers[..].pointer, numbers.length);
}
```

### Assembly

```tempra
uint64 readClock()
{
    comptime if (target.architecture == .X64)
    {
        var uint32 low;
        var uint32 high;
        unsafe asm("rdtsc") { out("eax") low, out("edx") high };
        return cast<uint64>(high) << 32 | cast<uint64>(low);
    }
    return 0;
}
```

`in`, `out` and `inout` connect registers with values, and `clobber("rcx")` names one that the code changes. The text can have several lines between `"""`. The names of the registers are those of the processor: `rax` for `X64`, `x0` for `Arm64`, `eax` for `X86` and `r0` for `Arm32`.

## C and C++

### Headers of C

```tempra
import c "stdlib.h" as c;
import c "string.h" as strings;

usize lengthInC()
{
    return unsafe strings.strlen("four\0".pointer);
}
```

The compiler reads the header with Clang. Its functions, types, variables, enums and macros with a value are then there under the name after `as`. `"..."` looks next to the file first, and then in the folders of the project and of the system.

| In C | In Tempra |
|---|---|
| `int`, `unsigned`, `long long`, `size_t`, `double` | `int32`, `uint32`, `int64`, `usize`, `float64` |
| `char` | `char8` |
| `const T *`, `T *` | `?raw *T`, `?raw *var T` |
| `void *` | `?raw *var void` |
| `struct Point` | `c.Point`, with the same layout |
| `int (*f)(int)` | `?raw int32(int32)` |
| `#define LIMIT 8` | `c.LIMIT` |

Calls are `unsafe`. `unsafe import c "..." as c;` allows them all at once.

A safe function around a call says what C cannot say. Here, `sortWithC` takes a slice, so the address and the number of items always belong together:

```tempra
import std.console;
import c "stdlib.h" as c;

/// C calls this with the addresses of two items.
extern "C" int32 compareNumbers(?raw *void a, ?raw *void b)
{
    val first = unsafe *bitCast<raw *int32>(a);
    val second = unsafe *bitCast<raw *int32>(b);
    return if (first < second) -1 else if (first > second) 1 else 0;
}

void sortWithC([]var int32 numbers)
{
    unsafe c.qsort(numbers.pointer, numbers.length, sizeOf<int32>(), compareNumbers);
}

void main()
{
    var numbers = [5, 2, 9];
    sortWithC(var numbers);
    console.printLine("{numbers[0]} {numbers[1]} {numbers[2]}");
}
```
```text
2 5 9
```

Three things to take care of with C:

- A text for C ends with a 0. A `str` does not, so write it at the end: `"{name}\0"`, or `"name\0"` for a literal.
- A pointer from C can be null. `val home = unsafe c.getenv("HOME\0".pointer) ?? return;` asks once, and then it is there.
- What C allocates, C has to free: `defer unsafe c.free(memory);`.

C code can be part of the program: `tempra build main.tempra shapes.c -lm`, or in [the project file](library/std.projects.md).

### Functions for C

```tempra
extern "C"
{
    int32 abs(int32 number);
    @name("llabs")
    int64 absoluteOf(int64 number);
}

/// C can call this as `int addNumbers(int, int)`.
public extern "C" int32 addNumbers(int32 a, int32 b)
{
    return a + b;
}

void use()
{
    val five = unsafe abs(-5);
}
```

Only types that C knows can be in there: numbers, raw pointers, `extern struct`, and `raw` functions. C has a `float128` on Linux, except with `arm32`, on Android, except with `arm32`, and on Windows, except with `arm64`. Elsewhere, pass a pointer to one.

### Headers of C++

`import cpp "vector" as cpp;` works in the same way, and the names keep their namespaces: `cpp.std.vector<int32>`.

- An object of a class is made with `new`, owned by an `own *T`, and ended by its destructor. A class that C++ copies byte by byte is a plain value.
- `const T&` is a parameter to read, `T&` one with `var`. A `const std::string&` takes any `str`.
- Overloads, operators and defaults work. `clone()` is the copy constructor, `value()` is `*x`, `call()` is `x()`, and `assign()` is `=`.
- A container with its items in a row has checked indexes, slices and loops. Maps and sets work in loops.
- A call needs `unsafe` if a raw pointer goes in, if C++ gives back an address whose owner nobody knows, or if an object may keep the address of what it gets by reference. The class shows that: it has a pointer, a reference or a view of this type. The compiler cannot see it if a function keeps the address in a variable of its own, or in a class that the header only mentions.
- A variable that can change needs `unsafe` as well. An object that has a pointer in it cannot go to other threads, unless a struct around it says `unsafe Sendable`.
- An exception ends the program. After `import cpp "..." as x throws;` calls give a [`CppError`](library/core.basics.md#cpperror) instead.

The compiler brings the library of C++ along for Linux, Windows, Android and the web, so nothing has to be installed. It is the one of LLVM, and is compiled the first time that a program needs it. On macOS, in a developer prompt of Visual Studio, and for static libraries, it is the one of the system.

Not there yet: Tempra classes built on classes of C++, and function templates without written arguments.

### Programs for the web

`--target web` makes WebAssembly: `name.wasm`, with `name.js` that starts it and the page `name.html`. It runs in browsers and in Node. An address has 32 bits there, and so has `usize`. `target.system` is `.Web`, and `target.architecture` is `.Wasm32`.

Files of JavaScript among those of a program have the functions of its `extern "C"` blocks. The compiler reports a function that is in none of them. Each file exports a function that gets the object `web` and returns the others, or a promise of them, for which the program waits:

| Part of `web` | What it does |
|---|---|
| `text(address, length)` | Reads a text. Without `length`, it ends with a 0, as in C |
| `putText(text, address, size)` | Writes a text into memory of the program, and returns its length |
| `bytes(address, size)` | A `Uint8Array` that shares the memory |
| `memory` | The whole memory. Ask for it each time, because it is another one after it has grown |
| `call(callback, ...)` | Calls a `raw` function that the program has given |
| `exports` | The functions that the program has as `public extern "C"` |
| `keep(object)`, `get(number)`, `release(number)` | A number that stands for an object of JavaScript, since a program can only have numbers. 0 is `null` |
| `stayAlive()`, `letEnd()` | The program goes on after `main` between these two |
| `fail(problem)`, `hasEnded` | Ends the program with an error, and tells whether it has ended |
| `isNode` | Whether there is no page |

A page has no files, no other programs, and nothing that waits. In Node, there are files. Not there yet: threads.

### Systems with 32 bits

| `--target` | Where the program runs |
|---|---|
| `x86-linux`, `x86-windows`, `x86-android` | Processors with SSE2, which are all from the Pentium 4 and the Athlon 64 on. Systems with 64 bits also run these programs |
| `arm32-linux`, `arm32-android` | ARMv7 with the instructions for floats, as in the Raspberry Pi 2. `armv6-linux` is for the first one |
| `x86-none`, `arm32-none` | Nothing but the processor. `arm32-none` is for microcontrollers from the Cortex-M3 on, `armv6m-none` for the M0, `armv8m.main-none` for the M33, and `armv7a-none` for larger processors |

An address has 32 bits there, and so have `usize` and `isize`. `target.architecture` is `.X86` or `.Arm32`, and `target.architecture.addressBits` is 32. All numbers work as they do elsewhere, from `int1` to `int65535` and up to `float128`. What the processor cannot do takes more instructions.

- An `int64` in an `extern struct` is where C has it: at a multiple of 4 on Linux with `x86`, and of 8 on all others.
- Windows calls functions in two ways on `x86`. The compiler knows which of its functions need which one, and passes your own in the right way when Windows calls them back.
- Linux keeps time and file sizes in 64 bits, so programs work after 2038 and with files of more than 2 GB. On kernels before 5.1, and on Android, the clock of the system itself ends in 2038.
- A program without a system brings `write` and `abort` along, which the messages of failed checks need, or a function with `@trapHandler`.

## Built-in functions

These need no import, and the ones in the lower part are `unsafe`:

| Function | What it does |
|---|---|
| `cast<To>(value)`, `truncate<To>(value)` | See [conversions](#conversions) |
| `sizeOf<T>()`, `alignOf<T>()` | How many bytes a value takes, and what its address is a multiple of |
| `typeInfo<T>()`, `typeName<T>()` | See [asking about types](#asking-about-types) |
| `hashOf(value)` | A number that is the same for equal values |
| `panic("message")` | Stops the program |
| `expect(condition)` | Makes a test fail |
| `embed("path")` | The bytes of a file, as a part of the program |
| `compileError("message")` | An error of the compiler, if this code is compiled |
| `bitCast<To>(value)` | The same bytes as another type. It needs `unsafe` if one of the two is not a number or a vector of numbers |
| `uninitialized<T>()` | A value of any bytes, which has to be written before it is read |
| `offset(pointer, count)` | The address so many values further |
| `sliceFrom(pointer, length)` | A slice of what begins at an address |
| `moveOut(pointer)`, `moveInto(pointer, value)`, `destroy(pointer)` | Take a value out of memory, put one in, or end it there |
| `volatileRead(pointer)`, `volatileWrite(pointer, value)` | Exactly one access, for hardware |

More functions that need no import, such as `min`, `max`, `exchange` and `compare`, are in the [core library](library/README.md).

## Attributes

| Attribute | In front of | Meaning |
|---|---|---|
| `@align(16)` | a struct | What its address is a multiple of |
| `@name("text")` | a function or variable for C | Its name for the linker |
| `@section(".text")` | a function, a global variable | Where the linker puts it |
| `@optionalResult` | a function | A call may ignore the result |
| `@escapes` | a parameter | The function keeps this borrowed value after the call |
| `@sendable`, `@shared` | a parameter that is a function | See [threads](#threads) |
| `@stepLimit(1000000)` | a function | How much work it may do while compiling |
| `@naked` | a function | It consists only of assembly |
| `@trapHandler` | a function | It is called when a check fails, for machines without a system |

## Modules and projects

`import drawing.colors;` loads the file `drawing/colors.tempra`, counted from the folder of the first file or from the source folder of the project. Its public names are then behind `colors.`. `import drawing.colors as paint;` gives it another name, and `public import` passes it on to those who import this module. `import drawing.colors { Color, mix };` makes only these names known, and they stand alone: `Color`, not `colors.Color`. To use both, write two imports. Two modules can import each other. The [standard library](library/README.md) begins with `std.`.

Every file is a module, and there is nothing to write at its top. A project of some size could look like this:

```text
stock/
    project.tempra
    source/
        main.tempra          import orders;   import drawing.colors;
        orders.tempra
        drawing/
            colors.tempra
            charts.tempra    import drawing.colors;
```

The path always starts at `source`, also in `charts.tempra`. Put into one file what belongs together and changes together. What is not `public` stays inside of it, so a file is also what keeps its secrets.

A project is a folder with the file `project.tempra`, which has a value `project`:

```tempra
Project project = Project
{
    name = "stock",
    version = "1.2.0",
    outputs =
    [
        Output { name = "stock", files = ["c/*.c"] },
        Output { name = "stockCore", kind = .StaticLibrary, source = "source/core.tempra" },
    ],
    includeFolders = ["c"],
    definitions = if (target.system == .Windows) ["NOMINMAX"] else [],
};
```

[`std.projects`](library/std.projects.md) describes all fields. The file runs while compiling and has no access to anything, so opening a project is harmless.

### Projects in C and C++

`tempra new --cpp <folder>` makes a project in C++, and `--c` one in C. Its `project.tempra` describes it as for any other project, and nothing else is needed: no other compiler, no Make and no CMake.

<!-- not checked -->
```tempra
Project project = Project
{
    name = "stock",
    cppStandard = "c++20",
    files = ["source/**/*.cpp"],
    includeFolders = ["source"],
};
```

- **`files`** lists what is compiled. `source/*.cpp` means all of these files in a folder, and `source/**/*.cpp` those in the folders in it as well, so a new file belongs to the project by itself.
- **The program** starts in `main.cpp` or `main.c` in the folder `source` if there is no `main.tempra`. `source` in an `Output` names another file.
- **`cppStandard`** and **`cStandard`** choose the version, such as `c++20`, `gnu++23` or `c11`. Without them, C++ is `c++23`. Packages keep their own. For files without a project, there is `-std=c++20`.
- **Packages** work as in Tempra: the C and C++ files of a package are compiled along with the project, and its `includeFolders` have the headers.

### Packages

A package is another project that this one uses. Its modules are imported with its name in front, `import shapes.circles;`, and the headers of its `includeFolders` with `import c`.

| Command | What it does |
|---|---|
| `tempra add <name>` | Adds a package from [TempraPackages](https://github.com/AlpineCone/TempraPackages). `tempra add --list` shows which there are |
| `tempra add <git address> [folder in it] [--version <tag, branch or commit>]` | Adds one from any Git repository |
| `tempra add <folder>` | Uses a project on this computer, where it is |
| `tempra update [<name> [<version>]]` | Fetches the newest version of one package, or of all |
| `tempra update --missing` | Fetches what is not in `libraries`, exactly as the project lists it |
| `tempra add <name> --sources` | Adds the source files of a package, and not its [compiled library](#compiled-libraries). `tempra update <name> --sources` changes to them later, and `--prebuilt` changes back |
| `tempra remove <name>` | Takes one away, with its copy in `libraries` |
| `tempra packages` | Lists them |

These commands copy the package into `libraries` and change `packages` in `project.tempra`, where comments stay. A build downloads nothing.

- **Packages of packages** come along by themselves. Only the project that lists a package can import its modules.
- **What the project lists itself decides** for everybody. If two packages bring different versions of the same C code, the compiler names both, and adding that package to the project settles it.
- **`tempra update`** follows a branch to its end. From a version such as `v1.4.0` it goes to the newest one with the same first number, and mentions if there is a higher one. `tempra update lines v2.0.0` goes there. A copy that was changed by hand is left alone, unless you say `--force`.
- **Every package stays at one commit** until you update it. The project lists the `commit` and a `hash` of the files, so `tempra update --missing` gives everybody the same ones, even if somebody has moved a branch or a tag. If the version is a commit itself, `tempra update` changes nothing.

#### Compiled libraries

The packages in TempraPackages are compiled already, for Linux, Windows, macOS and Android on x64 and ARM64, and for the web. `tempra add sdl` gets the headers and the library for this computer, so nobody has to wait until all of SDL is compiled. The library is optimized, also in a program without optimization, and has all that belongs to the package. Other packages that it needs are libraries of their own.

- **Other targets** have libraries of their own. Those in `targets` of the project come along. For one more, write `tempra update --missing --target arm64-linux`. The build says so if one is not there.
- **Source files** come with `--sources`. A package needs them if a macro in `definitions` changes it, such as `SDL_NO_AUDIO`, which leaves sound out of SDL. `tempra add` sees that by itself, and the build says it if the macro comes later. They are also there for packages and versions that nobody has compiled.
- **The project lists a hash** that counts for the libraries too, and the compiler looks at it. The libraries do not go into Git, because the package has a `.gitignore`. After `git clone`, `tempra update --missing` gets them.

A repository on GitHub can have such libraries for its own packages, if they are in folders of it. `tempra pack` compiles the package in this folder for one target into `build/pack`, or the folder behind `-o`, where several targets can come together. `--setting 'SDL_NO_*'` names macros that would change it. The files go into a release `prebuilt-<name>-<number>`, where the number is the start of what `git rev-parse HEAD:<folder>` says, with 12 digits. `package.tar.gz` has everything but the folder `prebuilt`, and an archive such as `x64-linux.tar.gz` has `prebuilt/x64-linux`. [The workflow of TempraPackages](https://github.com/AlpineCone/TempraPackages/blob/main/.github/workflows/libraries.yml) does all of that.

#### Libraries for others

A static library contains everything that it needs: the C and C++ files of the project, its packages, and other static libraries. It also names the libraries of the system, and linkers read that, so a program that links the library names nothing else. Linkers for Linux other than LLD ignore those names and want them, for example `-lm`.

## Tests

A test stands in the same file as the code that it tests, so it can use everything there:

```tempra
/// How many boxes are needed for so many things.
int32 boxesFor(int32 things, int32 inOne)
{
    return (things + inOne - 1) / inOne;
}

test "boxes that are full, and one that is not"
{
    expect(boxesFor(10, 5) == 2);
    expect(boxesFor(11, 5) == 3);
}

test "nothing needs no box"
{
    expect(boxesFor(0, 5) == 0);
}
```

`tempra test` runs the tests of a file, or of all modules that a project uses. `tempra test boxes` runs those with this word in their names. A test fails if an `expect` is false, if it ends with an error through `try`, or if the program stops. The others go on. Tests are not in the finished program.

If the first `expect` had a mistake in it, `tempra test` would show both sides:

```text
source/boxes.tempra:9:12: expected boxesFor(10, 5) == 3
    left:  2
    right: 3
Failed: boxes that are full, and one that is not

2 tests, 1 failed
```

Good things to test are the ends: nothing, one, exactly full, one too many. And whenever you find a mistake, write a test that shows it first, and then correct it. Then it never comes back. Code that reads and prints is hard to test, so let a function work out a value and another one print it.

## The compiler

| Command | What it does |
|---|---|
| `tempra build` | Builds the project in this folder, or the file that is named |
| `tempra run` | Builds it and runs it. What follows the file is for the program |
| `tempra debug` | Builds it and runs it in GDB or LLDB |
| `tempra test` | Runs the tests |
| `tempra check` | Only looks for errors |
| `tempra format` | Puts files into the usual style, but no packages in `libraries`. `--check` only names them |
| `tempra docs` | Writes a page in Markdown about each module, from its comments. It reads `source` and writes to `docs`, unless you name others: `tempra docs library -o pages`. If the folder has a `README.md`, the list of modules begins with it |
| `tempra new` | Makes the folder of a new project. `--library` makes one for others to use, and `--cpp` or `--c` one in C++ or C |
| `tempra add`, `tempra update`, `tempra remove`, `tempra packages`, `tempra pack` | See [packages](#packages) |
| `tempra outputs` | Lists the programs and libraries that the project builds, with the file where each one begins |
| `tempra explain` | Explains a kind of error, with an example and how to do it right: `tempra explain moved-value`. Without a name, it lists all of them. See [errors explained](errors.md) |
| `tempra version` | Says which version of Tempra and LLVM this is, and where it stands |
| `tempra upgrade` | Replaces this compiler with the newest release, and also the editor if that is next to it. `--check` only looks for one |
| `tempra language-server`, `tempra debug-adapter` | Help editors |
| `tempra clangd` | Helps editors with C and C++. It is the clangd of LLVM, a part of the compiler, and takes the same options |
| `tempra compile-commands` | Writes `build/compile_commands.json`, which tells clangd and other tools how the C and C++ files of the project are compiled. For files that are named, it prints the same |

| Option | Meaning |
|---|---|
| `-O0` `-O1` `-O2` `-O3` `-Os` `-Oz` | How much to optimize for speed, or for size. `-O0` is the default |
| `-o <file>` | The name of the output |
| `--emit <kind>` | `executable`, `static-library`, `shared-library`, `object`, `assembly` or `llvm` |
| `--target <target>` | `x64`, `arm64`, `x86` or `arm32`, with `linux`, `windows`, `macos`, `android` or `none`: `arm64-linux`. Or `web`, see [programs for the web](#programs-for-the-web). See also [systems with 32 bits](#systems-with-32-bits) |
| `--cpu <name>` | The oldest processor that has to run it, such as `x86-64-v3`, or `native` for the one of this machine. See [fast programs](#fast-programs) |
| `--overflow <stop\|wrap>` | What a number does that gets too large |
| `-g` | Debug information. It is always there with `-O0` |
| `--strip` | No debug information and no names |
| `--warnings <level>` | `none`, `usual` or `all`. See [warnings](#warnings) |
| `--no-progress` | Does not name each file while it is compiled. See [building again](#building-again) |
| `--warnings-as-errors` | Fails if there is a warning, for tests on a server |
| `--dynamic` | Uses the C library of the system where the program runs, on Linux |
| `--no-console` | No console window, on Windows |
| `-l<library>` `-I<folder>` `-D<name>` `-std=<version>` `--framework <name>` `--sysroot <folder>` | For C and the linker |

The commands also take files in C and C++ alone, so `tempra build -O2 main.c shapes.cpp -o shapes` is a complete C and C++ compiler. In a project, `source = "c/main.c"` says the same about an output.

Every compiler builds for every target. Only C code for macOS that uses Apple's own headers needs those, with `--sysroot`.

### Warnings

The compiler warns about code that works but has something left over. `usual`, the level without an option, names

- imports and variables that nothing uses,
- variables that only get values which nobody reads.

`all` also names parameters that a function does not need, and functions, types and variables of a file that the file does not use and that are not `public`. The name `_` is for what has to be there but is not needed: `for (_ in 0..3)`. A variable whose type has a destructor is never named, because its end does something.

A project chooses its level with `warnings = .All`. The same level counts for C and C++, where `usual` is what Clang says without options, and `all` is `-Wall -Wextra`. Packages never warn.

### Building again

`tempra build` and `tempra run` only do what is necessary. If no file and no option is different from the last time, there is nothing to build. After a change in one file, the code of most other files is taken from the last time, and only the code that depends on the change is compiled, on all processors. The same is true for C and C++ files and for headers. Each file that is compiled is named, such as `[2/7] source/shapes.tempra`, unless there is `--no-progress`.

Switching between options or branches and back is fast as well, because what was compiled before is still there.

All of this lies in the folder for caches of the user, such as `~/.cache/tempra` on Linux, `~/Library/Caches/tempra` on macOS and `%LOCALAPPDATA%\tempra` on Windows. Parts that nobody needs for 30 days go away. The folder can be deleted at any time, and then the next build does everything once.

For this, a program is compiled in parts, about one for each file. `-O1`, `-O2` and `-Os` still put short functions of other files and all generic ones where they are called. `-O3` and `-Oz` compile the whole program at once, which can make it a bit faster or smaller, but each change then takes as long as the first build. Small programs are always compiled at once.

### Fast programs

`-O2` is for programs that others use, and `-O3` makes a few of them faster, with more code. LLVM does the work for both, as it does for C++. Tempra adds a few things of its own:

- **Checks of indexes** move in front of a loop where that is possible: `for (i in 0..count)` with `items[i]` looks at `count` once, and the loop runs without checks. If an index is going to be wrong, the loop runs with them and stops at the right place. `for (item in items)` never has any.
- **Methods of open classes and interfaces** are called directly where the program has only one or two classes that they can belong to.
- **Conditions in loops** are no reason to go one step at a time: where a loop reads an element only sometimes, but always its neighbors, it can still calculate with vectors.
- **Memory** comes from an allocator of its own with a part for each thread, on Windows, macOS and Linux. C and C++ code in the same program keeps using the one of the C library, so memory that C allocates also has to be freed by C.

What a program calculates stays the same on every processor and with every option for speed. LLVM never changes the order of calculations with real numbers, and never multiplies and adds in one step, as C may do on some processors.

A program runs on every processor of its kind, back to those of 2003 for `x64`. If it only has to run on newer ones, say so: with `--cpu x86-64-v3`, for computers from about 2015 on, or `cpu = "x86-64-v3"` in the project, loops calculate with larger vectors. `--cpu native` uses all that the machine has on which you build, and then the program may not run on others.

The folder [`benchmarks`](https://github.com/AlpineCone/Tempra/tree/main/benchmarks) has programs in Tempra and in C or C++ that do the same, with the times of both.

## What the compiler says

An error names the file, the line and the column, says what is wrong, and often how to put it right:

```text
main.tempra:12:9: error: Cannot assign to 'count', because it is immutable. [immutable]
   9 |     val count = 0;
     |         ----- 'count' is declared here without 'var'.
  ...
  12 |         count += 1;
     |         ^^^^^
     = help: Declare 'count' with 'var' instead of 'val'.
1 error. Run 'tempra explain immutable' to learn more.
```

`^^^` is under the place of the error, and `---` under others that have to do with it. A line with `note` tells the rule behind it, and one with `help` what to do. If a name looks like a mistake in typing, the help has the one that you may have meant.

The word in brackets is the topic. `tempra explain immutable` shows what stands about it in [errors explained](errors.md): why the rule is there, an example of the error, and how to do it right. `tempra explain` without a topic lists all of them. In the editors, the topic is a link to the same page.

In a terminal, the compiler uses colors. `NO_COLOR=1` in the environment turns them off.

Start with the first error. The others are often only there because of it. These are the ones that puzzle people most at the start:

| Error | What it means | What helps |
|---|---|---|
| `cannot assign to 'x', because it is immutable` | `val`, or a parameter without `var` | `var` in front of the name or the parameter |
| `this method only reads its object` | A method changes a field | `var` after the parentheses of the method |
| `expected 'string', found 'str'` | The place needs a text of its own | `string(text)` makes a copy |
| `expected 'int32', found '?int32'` | There may be nothing | `??`, or `if (val number = ...)`. See [optionals](#optionals) |
| `'SystemError!string' has no member 'length', because it may be an error` | It can be an error | `try` in front, or `catch` behind. See [errors](#errors) |
| `this call can fail, but its error is not handled` | The same, for a call alone | The same |
| `'int32' and 'usize' cannot be combined` | Two types where neither holds all values of the other | `cast` one of them. See [conversions](#conversions) |
| `'a' may have no value here` | There is a way around the assignment | A value in every branch, or one at the start |
| `'x' was moved in line 8` | It has another owner now | Use it before that line, or pass on a copy. See [moving](#moving) |
| `'x' is moved in an earlier pass of this loop` | A loop moves the same value again and again | Make the value in the loop, or let the function borrow it |
| `an element cannot be moved out of its list` | `val a = list[0]` would leave a hole | Borrow it with `&list[0]`, or `list.removeAt(0)` |
| `'x' cannot be changed here, because it is borrowed in line 8` | It would change while something points into it | See [borrowing](#borrowing) |
| `the result would point to 'x', which ends with the function` | A pointer to something that will be gone | Return the value itself |
| `would keep a pointer to something that it does not own` | A `str`, a slice or a pointer in an ordinary struct | A `string` or a `List` in it, or a [`ref struct`](#ref-struct) |
| `'string' does not implement 'Copyable'` | Generic code needs more than the type has | Another function, or an interface for the type |
| `this 'switch' has no case for '.B'` | A value would fit nowhere | A case for it, or `else` |
| `the result of this call is not used` | The result is lost | Use it, or `_ = f();` |
| `'x' of 'P' can be used only in its file` | It is not `public` | `public` in front of it, or a method that does what you need |

## When a check fails

Some mistakes show up only while the program runs:

- an index or a range outside of its list
- a division by zero, or a shift that is too wide
- a `cast` of a value that does not fit
- a number that gets too large, in builds [that check it](#overflow)
- no memory left for a `new`
- a call of `panic`

Then the program writes the file, the line and the reason, such as `main.tempra:8:18: The program stopped: The index is out of range.`, and ends at once. Destructors do not run, and nothing can catch it. In a debugger, it stops at that place. A test that ends this way has failed, and the next one runs.

These checks are also there in optimized programs, except for the one for large numbers. They are for mistakes in the program, so the way to deal with them is to correct it. What can go wrong in a correct program needs an answer in the code instead: a file that is not there is an [error](#errors), and an entry that is not in a map is [`null`](#optionals). Where an index comes from outside, compare it with `length` first.
