# Tempra reference

This page has every rule of the language, for looking things up. To learn Tempra, start with the [guide](guide.md). What comes with it is in the [standard library](library/README.md).

The examples are compiled whenever Tempra changes. A comment `// Error:` marks a line that the compiler refuses, with the message that it gives. The [formal grammar](../tests/grammar/tempra.lark) is the last word about the syntax.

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
- [C and C++](#c-and-c): [headers of C](#headers-of-c), [functions for C](#functions-for-c), [headers of C++](#headers-of-c-1)
- [Built-in functions](#built-in-functions) and [attributes](#attributes)
- [Modules and projects](#modules-and-projects), [tests](#tests), [the compiler](#the-compiler)
- [When a check fails](#when-a-check-fails)

## Files and names

A file ends in `.tempra`, is text in UTF-8, and is one module. It holds imports, types, functions, global variables and tests, in any order. A name can be used above the place where it is declared.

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

A block of code in the documentation that begins with ` ```tempra ` is a test: `tempra test` compiles and runs it. The comments at the start of a file are about the whole module.

### Names and style

A name consists of letters of English, digits and `_`, and does not begin with a digit. By convention, types and the values of enums begin with a capital letter, as in `FileKind.Folder`, and everything else with a small one, as in `readText`. `tempra format` puts everything else into the usual style, with braces on lines of their own.

A local variable cannot have the name of another local variable or parameter that is still there. It can have the name of a module or of a built-in function.

### Keywords

These words cannot be names:

`abstract` `as` `asm` `async` `await` `base` `break` `catch` `class` `comptime` `continue` `defer` `discard` `else` `enum` `errdefer` `extern` `fail` `false` `for` `if` `import` `in` `interface` `internal` `new` `null` `operator` `override` `own` `private` `protected` `public` `raw` `ref` `return` `static` `struct` `switch` `this` `true` `try` `type` `union` `unsafe` `val` `var` `virtual` `while` `yield`

`async`, `await` and `yield` have no meaning yet. The words `from`, `test`, `open`, `packed`, `throws`, `c` and `cpp` only mean something in certain places, and can be names.

If a header of C or a JSON text uses a keyword as a name, it works after a dot: `event.type`. For the fields of your own structs in JSON, add an `_`, as in `type_`.

## Literals

### Numbers

| Written | Meaning |
|---|---|
| `255`, `1_000_000` | A whole number. An `_` can stand between digits |
| `0xFF`, `0b1010`, `0o17` | The same in base 16, 2 and 8 |
| `1.5`, `6.02e23`, `1e-3` | A number with a fraction |

There are digits on both sides of the point. A literal has no type of its own. It takes the one that is needed, if its value fits there, and is otherwise an `int32` or a `float64`:

```tempra
uint8 small = 200;
float32 half = 0.5;
float64 three = 3;
val number = 7;
uint8 large = 300; // Error: 300 does not fit in 'uint8'
```

### Characters

`'a'` is one character. It fits into a `char8` if it is a part of ASCII, and into a `char16` or `char32` otherwise. Without a type that is needed, `'a'` is a `char8`, and `'ß'` a `char32`.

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

A text with values is put together where it is needed. `console.printLine` and others take a `Format`, and write the pieces one after the other without making a `string` first.

### Lists

`[1, 2, 3]` has the items one after the other, and `[0; 100]` has the same value 100 times. That is an array, or whatever is needed: a `List`, a `Set` or a slice.

```tempra
val row = [1, 2, 3];
List<string> names = ["Ada", "Bob"];
var Set<int32> primes = [2, 3, 5];
[16]uint8 zeros = [0; 16];
```

## Types

A type is read from left to right. `?*[]int32` is an optional pointer to a slice of `int32`. Parentheses group where that is needed.

### Number types

| Type | Values |
|---|---|
| `int8` to `int128` | Whole numbers |
| `uint8` to `uint128` | Whole numbers that are not negative |
| `int1` to `int65535`, `uint1` to `uint65535` | Any other number of bits |
| `isize`, `usize` | As wide as an address. Lengths and indexes are `usize` |
| `float16`, `float32`, `float64`, `float128` | Numbers with a fraction, as IEEE 754 defines them |
| `bfloat16` | As wide as `float16`, with the range of `float32` and less precision |
| `float8` to `float128` | Any other number of bits. They are calculated in the next larger type of the processor and then rounded, or in software |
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
uint32 other = count; // Error: expected a uint32, found an int32
```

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

Text is UTF-8. `length`, indexes and slices count bytes, and `text.characters()` goes over whole characters. A literal can be both without a copy. `string(text)` makes a text of its own, and so does `text.clone()` for a `string`.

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

`x[2..5]` has the items 2, 3 and 4. Either side can be left out. `length` is the number of items. An index or a range that is not there stops the program, and the compiler refuses it if it can see that already.

### Pointers

| Type | What it is | How it is made |
|---|---|---|
| `*T` | Borrowed, to read | `&place` |
| `*var T` | Borrowed, to change. Nobody else can use the value in the meantime | `&var place` |
| `own *T` | Owns a value in memory of its own | `new T(...)` |
| `raw *T`, `raw *var T` | An address that nobody checks | from C, or from a pointer |

A pointer is never null unless its type has a `?` in front, and that costs no space. `*pointer` is the value. Fields and methods need no `*`: `pointer.name`.

A pointer to an interface or an `own` pointer to a class can lead to a value of another type that fits.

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
    val sum = age + 1; // Error: '+' does not work on '?int32'
}
```

That works for local variables, parameters, and fields of them, until something may change them. `a ?? b` is `a` if there is something, and `b` otherwise. `b` can also be `return`, `fail`, `break`, `continue`, or a function that never comes back.

### Results

`E!T` is a `T` or an error of the type `E`, which is an enum. `!T` is a `T` or any error: the compiler collects the errors that can happen in the function. See [errors](#errors).

### Function types

`int32(str, bool)` is a function that takes a `str` and a `bool` and gives an `int32`. The parameters can have `var` and `own`.

| Type | What it is |
|---|---|
| `void(int32)` | A borrowed function, with what it uses from around it |
| `own void(int32)` | One that owns what it uses, so that it can be kept |
| `raw void(int32)` | Only the address of a function, as C has it |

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

A variable has to have a value on every way to a place where it is read. One without `var` gets a value exactly once.

It exists until the end of the block that it is declared in. See [when things end](#when-things-end).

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
    plain += 1; // Error: 'plain' can be changed from everywhere
}
```

A global with `var` can only be used in `unsafe` code, because two threads could change it at once. An `Atomic` or a `Locked` needs neither.

## Expressions

### Operators

From those that bind most to those that bind least:

| Operators | Meaning |
|---|---|
| `a.b` `a(b)` `a[b]` `a[b..c]` `a { b = c }` | Members, calls, items, parts, new values |
| `-a` `!a` `~a` `*a` `&a` `&var a` `try a` `comptime a` `unsafe a` | One value |
| `*` `/` `%` `*%` | Products |
| `+` `-` `+%` `-%` | Sums |
| `<<` `>>` | Shifts |
| `&` | Bits that both have |
| `^` | Bits that one has |
| `\|` | Bits that one or both have |
| `==` `!=` `<` `<=` `>` `>=` | Comparisons. They cannot follow each other: `a < b < c` is an error |
| `&&` | Both. The right side only counts if the left one is true |
| `\|\|` | One of them. The right side only counts if the left one is false |
| `??` | What to take instead of `null` |

Bit operators bind more than comparisons, so `flags & mask == 0` means what it looks like. An argument is worked out before the one on its right.

Dividing whole numbers rounds toward zero, and the result of `%` has the sign of the left side. `>>` on a signed number keeps the sign. A shift by as many bits as the type has, or more, stops the program.

`==` works on numbers, characters, `bool`, texts, pointers (the same place), enums, and arrays, optionals and structs whose parts have it. `<` works on numbers and characters, and on types with `<=>`.

### Overflow

If the result of `+`, `-` or `*` does not fit, the program stops, as long as it is built without optimization. An optimized program wraps around, unless it is built with `--overflow stop`. It is never undefined.

`+%`, `-%` and `*%` wrap around on purpose, in every build. `tryAdd`, `trySubtract` and `tryMultiply` give null instead.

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

`switch` works as a value in the same way, as [described below](#switch).

### Short functions

`(a, b) => a + b` is a function without a name. The types of its parameters come from where it is used, or are written: `(int32 a) => a * 2`. After the `=>` stands a value, or a block.

It borrows the variables around it, and so it cannot outlive them. With `own` in front, it takes them over instead: `own () => run(server)`. Then it can be stored, returned, or given to a thread.

```tempra
own int32(int32) adder(int32 amount)
{
    return own (number) => number + amount;
}
```

### `new`

`new` makes a value in memory of its own, and gives a pointer that owns it.

| Written | Type |
|---|---|
| `new Node(1, 2)` | `own *Node`, with a constructor |
| `new Node { value = 1 }` | `own *Node`, with fields |
| `new int32(5)` | `own *int32` |
| `new [1, 2, 3]` | `own []int32` with these items |
| `new [0; count]` | `own []int32` with this many. The number can come from a calculation |

If there is no memory left, the program stops. `new?` in place of `new` gives null then.

## Statements

A block stands in braces and has its own variables. The body of `if`, `while` and `for` is always a block.

### Assignments

`a = b;` gives a place another value, and ends the old one. `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `^=`, `<<=`, `>>=`, `+%=`, `-%=` and `*%=` calculate with the old one. An assignment has no value, so it cannot be part of an expression. There is no `++`.

A result that is not used is an error. `_ = f();` ignores it on purpose. Functions with [`@optionalResult`](#attributes) and those of C do not need that.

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

The condition is a `bool`. Numbers and pointers are none.

### `while`

`while (condition) { ... }` runs its block as long as the condition is true. `break` leaves the loop, and `continue` goes on with the next round. `while (true)` without a `break` never ends, and the compiler knows that.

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
| `for (x in iterator)` | What `next()` gives, until it is null |

If a range ends before it starts, the loop does not run at all. The sequence cannot change while a loop goes over it.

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
| `1, 2, 3` | One of these |
| `else` | Everything |

After the `=>` stands a value, a call, an assignment, a jump, or a block. A comma follows, which can be left out after a block. There is no way from one case into the next.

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

### `defer` and `errdefer`

`defer` puts off a statement or a block to the end of the block around it, however that is left. `errdefer` does so only if the function ends with an error. They run in the opposite order, together with the destructors. Neither can contain a `return`, a `fail` or a `try`.

## Functions

```tempra
/// How far something falls in some seconds.
float64 distanceAfter(float64 seconds, float64 gravity = 9.81)
{
    return gravity * seconds * seconds / 2;
}
```

The type of the result stands in front of the name. A function that is not `void` has to end with a `return`, a `fail` or something that never comes back, on every way.

### Parameters

| Written | In the function | At the call |
|---|---|---|
| `T name` | Can be read | `f(value)` |
| `var T name` | Can be changed, and the caller sees that | `f(var place)` |
| `own T name` | Belongs to the function | `f(value)`. The variable cannot be used afterwards |

A parameter itself never changes, unless it has `var`. Reading does not copy: the compiler passes small values as they are, and large ones by their address.

`own` in front of `*`, `[]` or a function type belongs to the type, and such a parameter is always taken over: `own *Node node`.

Parameters at the end can have a default. It is a constant. The call leaves out as many as it wants from the end.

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

## Structs

A struct is a value with fields. It has no base type, but it can have [interfaces](#interfaces).

```tempra
struct Person
{
    public string name;
    public int32 age = 0;
}

val nobody = 0;

Person makeAda()
{
    return Person { name = "Ada", age = 36 };
}
```

`Person { ... }` works if there is no constructor, and all fields are visible. Every field without a default needs a value.

### Fields

Without a word in front, only the same file can use a field, a method, or anything else. These words open it:

| Word | Who can use it |
|---|---|
| none | The same file. There is no `private` |
| `internal` | The same project |
| `protected` | The class and those built on it |
| `public` | Everyone |

A default is a constant. Fields that are borrowed pointers need a [`ref struct`](#ref-struct).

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

What stands behind the parentheses says what the method does with the value: nothing means that it reads it, `var` that it can change it, and `own` that it uses it up. `this` is the value itself. It can be left out in front of fields and methods.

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

If a constructor fails, the fields that already have a value end, and the destructor does not run.

### Destructors

`~this()` runs when a value ends, and the fields end after it. It has no parameters and cannot fail. A type with a destructor is always moved and never copied, and nobody can take single fields out of it.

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

A struct whose fields all have `==` has it as well, without writing it, unless it has a destructor. The same is true for being a key in a map: a struct is `Hashable` if its fields are.

### `ref struct`

A struct that holds something borrowed is a `ref struct`. It cannot outlive what it points to.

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
    str text; // Error: 'Wrong' would keep a pointer to something that it does not own
}
```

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

## Classes

An object of a class lives in memory of its own. It is made with `new` and used through pointers. It never moves, and is never copied.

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

A class without a constructor can be made with `new Name()` if all of its fields have a default.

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
- In a text, an enum without data stands for its name.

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

In an interface, `Self` is the type that has it.

These interfaces of the [core library](library/core.basics.md) mean something to the language:

| Interface | What it gives |
|---|---|
| `Iterable<T>` | A `for` loop calls `next()` until it gives null |
| `Sequence<T>`, `VarSequence<T>` | Indexes, slices and loops, and everything that works on slices |
| `Formattable` | The value can stand in the braces of a text |
| `Ordered` | `<` and the like, with `operator <=>` |
| `Equatable`, `Hashable` | `==`, and keys of a map. Most types have both by themselves |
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

## Errors

A function that can fail has the type `E!T`, where `E` is an enum. `!T` collects all errors that can happen in it.

| Written | What it does |
|---|---|
| `fail .NotFound;` | Leaves the function with an error |
| `try f()` | The result, or leaves the function with the same error |
| `f() catch (e) value` | The result, or this value |
| `f() catch (e) return` | The result, or a jump. `fail`, `break` and `continue` work too |
| `f() catch (e) { ... }` | The result, or the block. If the result is used, the block has to end with a jump |

`e` is the name of the error in the part behind it. `_` leaves it out.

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
    digitOf("5"); // Error: this call can fail, and its error is not handled
}
```

An error can be passed on with `try` if the function has the same error type, or `!T`. An error of a `!T` can be told apart in a `switch` like that of any enum.

`fail`, `try` and `catch` are for what can go wrong in a correct program. For mistakes in the program there is `panic`.

## Ownership

### Moving

A value belongs to one variable, field, item or function at a time. Giving it to another one moves it, and the old place cannot be used until it gets a new value.

Some types are copied instead: numbers, `bool`, characters, enums and structs that have only such parts and no destructor, borrowed pointers to read, and `str`. The interface `Copyable` stands for them.

```tempra
val first = string("Ada");
val second = first;          // Moved.
val third = second.clone();  // Copied.
val length = first.length;   // Error: 'first' was given away
```

- A field can be moved out of a local struct that has no destructor. Then the rest can still be used, but not the whole.
- An item cannot be moved out of a list or a slice with an index. `list.removeAt(i)` does that, and `exchange(var list[i], other)` puts something else in its place.
- What a loop does over and over can only give away what it makes itself.
- If a value moves only on one side of an `if`, it is gone after both.

### Borrowing

A pointer, a slice, a `str` or a `ref struct` borrows what it points to. A borrow lasts until it is used for the last time. Meanwhile:

- A value that is borrowed to read can be read by all, and nobody can change, move or end it.
- A value that is borrowed to change can be used by nobody else.
- What it points to has to exist at least as long.

```tempra
var List<int32> numbers = [1, 2, 3];
val first = &numbers[0];
val sum = *first + numbers[1];
numbers.clear(); // Error: 'numbers' cannot be borrowed again here
val again = *first;
```

The compiler checks each function alone, and looks only at the declarations of others. That is why some of them need a [`from`](#results-that-point-somewhere). A value cannot hold a pointer into itself, because it may move.

A function that keeps a borrowed parameter in another one, such as `void keep(*T value) var` of a `ref struct`, ties both together: the value has to live as long as what keeps it.

### When things end

Local values end at the end of their block, the last one first. A value that nobody has ends at the end of the statement. The old value of a variable ends when it gets a new one. The items of a list end from the first to the last, and the fields of a struct after its destructor.

## Generic code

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
- The code can only do what the interfaces allow. It is checked once, where it is written.
- The arguments of a function can be left out if the values tell them. The type that the result is needed as counts as well.
- Each set of arguments makes code of its own.
- `comptime if` can ask what a type is, and only the side that counts is compiled.

`a < b > (c)` is read as generic arguments if one of `( ) . , ; ] }` follows after the `>`. Parentheses make it a comparison.

## Code at compile time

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

### The target

`target` says what the program is built for: `target.system`, `target.architecture`, `target.optimization`, `target.isAndroid` and `target.checksOverflow`.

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

A type that has a raw pointer and takes care of it can say `struct Handle : unsafe Sendable`. In your own functions, a parameter with `@sendable` is a function that another thread may call, and one with `@shared` may be called by several at once.

## Unsafe code

`unsafe` stands in front of an expression or a block. It allows these things, and nothing else changes:

- reading or changing through a raw pointer
- calling a function that is marked `unsafe`, or one from C
- reading a field of a `union`
- using a global variable with `var`
- [assembly](#assembly)
- built-in functions such as `offset` and `sliceFrom`

A function with `unsafe` in front of its type can only be called in `unsafe` code. Its body is checked like any other, so it needs `unsafe` as well where it does such things. Its comment should say what the caller has to take care of. A function with an `unsafe` block inside, but not in front, promises that it is right for all arguments.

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

`in`, `out` and `inout` connect registers with values, and `clobber("rcx")` names one that the code changes. The text can have several lines between `"""`.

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

Only types that C knows can be in there: numbers, raw pointers, `extern struct`, and `raw` functions.

### Headers of C++

`import cpp "vector" as cpp;` works in the same way, and the names keep their namespaces: `cpp.std.vector<int32>`.

- An object of a class is made with `new`, owned by an `own *T`, and ended by its destructor. A class that C++ copies byte by byte is a plain value.
- `const T&` is a parameter to read, `T&` one with `var`. A `const std::string&` takes any `str`.
- Overloads, operators and defaults work. `clone()` is the copy constructor, `value()` is `*x`, `call()` is `x()`, and `assign()` is `=`.
- A container with its items in a row has checked indexes, slices and loops. Maps and sets work in loops.
- A call needs `unsafe` if a raw pointer goes in, or if C++ gives back an address whose owner nobody knows.
- An exception ends the program. After `import cpp "..." as x throws;` calls give a [`CppError`](library/core.basics.md#cpperror) instead.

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

A page has no files, no other programs, and nothing that waits. In Node, there are files. Not there yet: threads, and the standard library of C++.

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

`import drawing.colors;` loads the file `drawing/colors.tempra`, counted from the folder of the first file or from the source folder of the project. Its public names are then behind `colors.`. `import drawing.colors as paint;` gives it another name, and `public import` passes it on to those who import this module. Two modules can import each other. The [standard library](library/README.md) begins with `std.`.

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

### Packages

A package is another project that this one uses. Its modules are imported with its name in front, `import shapes.circles;`, and the headers of its `includeFolders` with `import c`.

| Command | What it does |
|---|---|
| `tempra add <name>` | Adds a package from [TempraPackages](https://github.com/AlpineCone/TempraPackages). `tempra add --list` shows which there are |
| `tempra add <git address> [folder in it] [--version <tag, branch or commit>]` | Adds one from any Git repository |
| `tempra add <folder>` | Uses a project on this computer, where it is |
| `tempra update [<name> [<version>]]` | Fetches the newest version of one package, or of all |
| `tempra update --missing` | Fetches what is not in `libraries`, exactly as the project lists it |
| `tempra remove <name>` | Takes one away, with its copy in `libraries` |
| `tempra packages` | Lists them |

These commands copy the package into `libraries` and change `packages` in `project.tempra`, where comments stay. A build downloads nothing.

- **Packages of packages** come along by themselves. Only the project that lists a package can import its modules.
- **What the project lists itself decides** for everybody. If two packages bring different versions of the same C code, the compiler names both, and adding that package to the project settles it.
- **`tempra update`** follows a branch to its end. From a version such as `v1.4.0` it goes to the newest one with the same first number, and mentions if there is a higher one. `tempra update lines v2.0.0` goes there. A copy that was changed by hand is left alone, unless you say `--force`.
- **Every package stays at one commit** until you update it. The project lists the `commit` and a `hash` of the files, so `tempra update --missing` gives everybody the same ones, even if somebody has moved a branch or a tag. If the version is a commit itself, `tempra update` changes nothing.

A static library contains everything that it needs: the C and C++ files of the project, its packages, and other static libraries. It also names the libraries of the system, and linkers read that, so a program that links the library names nothing else. Linkers for Linux other than LLD ignore those names and want them, for example `-lm`.

## Tests

```tempra
test "adding"
{
    expect(1 + 1 == 2);
}
```

`tempra test` runs the tests of a file or a project, together with the examples in its documentation. `tempra test adding` runs those with this word in their names. A test fails if an `expect` is false, if it ends with an error through `try`, or if the program stops. The others go on. Tests are not in the finished program.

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
| `tempra new` | Makes the folder of a new project. `--library` makes one for others to use |
| `tempra add`, `tempra update`, `tempra remove`, `tempra packages` | See [packages](#packages) |
| `tempra outputs` | Lists the programs and libraries that the project builds, with the file where each one begins |
| `tempra version` | Says which version of Tempra and LLVM this is, and where it stands |
| `tempra upgrade` | Replaces this compiler with the newest release, and also the editor if that is next to it. `--check` only looks for one |
| `tempra language-server`, `tempra debug-adapter` | Help editors |

| Option | Meaning |
|---|---|
| `-O0` `-O1` `-O2` `-O3` `-Os` `-Oz` | How much to optimize for speed, or for size. `-O0` is the default |
| `-o <file>` | The name of the output |
| `--emit <kind>` | `executable`, `static-library`, `shared-library`, `object`, `assembly` or `llvm` |
| `--target <target>` | `x64` or `arm64`, with `linux`, `windows`, `macos`, `android` or `none`: `arm64-linux`. Or `web`, see [programs for the web](#programs-for-the-web) |
| `--cpu <name>` | The oldest processor that has to run it, such as `x86-64-v3`, or `native` for the one of this machine. See [fast programs](#fast-programs) |
| `--overflow <stop\|wrap>` | What a number does that gets too large |
| `-g` | Debug information. It is always there with `-O0` |
| `--strip` | No debug information and no names |
| `--warnings <level>` | `none`, `usual` or `all`. See [warnings](#warnings) |
| `--warnings-as-errors` | Fails if there is a warning, for tests on a server |
| `--dynamic` | Uses the C library of the system where the program runs, on Linux |
| `--no-console` | No console window, on Windows |
| `-l<library>` `-I<folder>` `-D<name>` `--framework <name>` `--sysroot <folder>` | For C and the linker |

The commands also take files in C and C++ alone, so `tempra build -O2 main.c shapes.cpp -o shapes` is a complete C and C++ compiler. In a project, `source = "c/main.c"` says the same about an output.

Every compiler builds for every target. Only C code for macOS that uses Apple's own headers needs those, with `--sysroot`.

### Warnings

The compiler warns about code that works but has something left over. `usual`, the level without an option, names

- imports and variables that nothing uses,
- variables that only get values which nobody reads.

`all` also names parameters that a function does not need, and functions, types and variables of a file that the file does not use and that are not `public`. The name `_` is for what has to be there but is not needed: `for (_ in 0..3)`. A variable whose type has a destructor is never named, because its end does something.

A project chooses its level with `warnings = .All`. The same level counts for C and C++, where `usual` is what Clang says without options, and `all` is `-Wall -Wextra`. Packages never warn.

### Building again

`tempra build` and `tempra run` only do what is necessary. If no file and no option is different from the last time, there is nothing to build. After a change in one file, the code of most other files is taken from the last time, and only the code that depends on the change is compiled, on all processors. The same is true for C and C++ files and for headers. Switching between options or branches and back is fast as well, because what was compiled before is still there.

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

## When a check fails

Some mistakes show up only while the program runs:

- an index or a range outside of its list
- a division by zero, or a shift that is too wide
- a `cast` of a value that does not fit
- a number that gets too large, in builds [that check it](#overflow)
- no memory left for a `new`
- a call of `panic`

Then the program writes the file, the line and the reason, and ends at once. Destructors do not run, and nothing can catch it. In a debugger, it stops at that place. A test that ends this way has failed, and the next one runs.
