# core.basics

Interfaces, comparisons, text, and what can be asked about types. This is always there, without
an import.

The interfaces say what generic code may do with a type. Most types have the first few by
themselves:

```tempra
import std.console;

struct Point
{
    int32 x;
    int32 y;
}

T largerOf<T : Ordered + Copyable>(T first, T second)
{
    return if (first > second) first else second;
}

void main()
{
    val point = Point { x = 1, y = 2 };
    console.printLine("{point == Point { x = 1, y = 2 }} {largerOf(3, 7)} {largerOf('a', 'b')}");
}
```
```text
true 7 b
```

| Name | What it is |
|---|---|
| [`Copyable`](#copyable) | Values that a plain copy of their bytes copies. |
| [`Equatable`](#equatable) | Values that `==` works on. |
| [`Hashable`](#hashable) | Values that can be keys in a map. |
| [`Ordered`](#ordered) | Values with an order. |
| [`Order`](#order) | Which of two values comes first. |
| [`compare`](#compare) | Compares two values once, where `<` and `==` would do it twice. |
| [`Cloneable`](#cloneable) | Values that can be copied with `clone`, even if they own something. |
| [`Number`](#number) | Numbers. |
| [`Integer`](#integer) | Numbers without a fraction. |
| [`Real`](#real) | Numbers with a fraction. |
| [`Iterable`](#iterable) | Gives one item after the other. |
| [`Sequence`](#sequence) | Values that have their items next to each other in memory, such as `List`. |
| [`VarSequence`](#varsequence) | The same for items that can be changed, as in `list[2] = x` and `for (var x in list)`. |
| [`Sendable`](#sendable) | Values that other threads can use. |
| [`ThreadSafe`](#threadsafe) | Values that several threads can use and change at once, such as `Atomic` and `Locked`. |
| [`Owned`](#owned) | Values that contain all that they need, so they can be kept for any time. |
| [`exchange`](#exchange) | Puts another value in a place, and returns the one that was there. |
| [`moveToHeap`](#movetoheap) | Puts a value into memory of its own. |
| [`giveUp`](#giveup) | Lets nobody own what the pointer leads to, for example to give it to C. |
| [`takeBack`](#takeback) | Makes a pointer own again what `giveUp` handed out. |
| [`CppError`](#cpperror) | What a function of C++ gives instead of a value when it throws, if its header is imported with `throws`. |
| [`System`](#system) | The system that a program runs on. |
| [`Architecture`](#architecture) | The kind of processor. |
| [`Optimization`](#optimization) | How much the compiler works on speed or size. |
| [`Target`](#target) | What the program is built for. |
| [`TrapInfo`](#trapinfo) | What a function with `@trapHandler` gets when a check fails. |
| [`TypeKind`](#typekind) | What kind of type `TypeInfo` is about. |
| [`TypeInfo`](#typeinfo) | What `typeInfo<T>()` gives. |
| [`FieldInfo`](#fieldinfo) | A field of a struct. |
| [`VariantInfo`](#variantinfo) | One of the values that an enum can have. |
| [`Space`](#space) | Memory for a value that is not there yet. |
| [`copyMemory`](#copymemory) | Copies bytes. |
| [`mixHash`](#mixhash) | Puts two numbers into one. |
| [`string`](#string) | Text that has its own memory and can grow. |
| [`compareTexts`](#comparetexts) | Which text comes first, by the numbers of their bytes. |
| [`TextWriter`](#textwriter) | Where text can go. |
| [`Formattable`](#formattable) | Values that can stand in braces in a text. |
| [`Alignment`](#alignment) | Where a text stands in the space that is reserved for it. |
| [`Notation`](#notation) | How a number is written. |
| [`FormatOptions`](#formatoptions) | What follows the `:` in braces. |
| [`FormatPart`](#formatpart) | A piece of a text with values in it. |
| [`Format`](#format) | A text with values in it, such as "{name} is {age}". |
| [`enumValueName`](#enumvaluename) | The name of the value of an enum without data. |
| [`writePadded`](#writepadded) | Text with spaces around it, up to a width. |

### Copyable

```tempra declaration
interface Copyable
```

Values that a plain copy of their bytes copies. Numbers have this, and
structs of such values that have no destructor.

### Equatable

```tempra declaration
interface Equatable
```

Values that `==` works on. All types have this whose parts have it.

### Hashable

```tempra declaration
interface Hashable : Equatable
```

Values that can be keys in a map. All types have this that have [`Equatable`](#equatable) and
whose parts have it, apart from numbers with a fraction. A type with its own `==`
has to declare it, with a method that gives equal values the same number.

- `uint64 hash()`

### Ordered

```tempra declaration
interface Ordered
```

Values with an order. Numbers and characters have this.

- `Order operator <=>(Self other)`

### Order

```tempra declaration
enum Order
{
    Less,
    Equal,
    Greater,
    Unordered, // As a number that is not a number. No comparison is true then.
}
```

Which of two values comes first. This is what [`compare`](#compare) and `operator <=>` give.

- `bool isLess()`

  Whether the first value is smaller.

- `bool isAtMost()`

  Whether the first value is smaller, or both are equal.

- `bool isGreater()`

  Whether the first value is larger.

- `bool isAtLeast()`

  Whether the first value is larger, or both are equal.

### compare

```tempra declaration
Order compare<T : Ordered>(T left, T right)
```

Compares two values once, where `<` and `==` would do it twice.

### Cloneable

```tempra declaration
interface Cloneable
```

Values that can be copied with `clone`, even if they own something. A struct or an enum
that has no `clone` of its own gets one that copies all of its fields or data:

    struct Person : Cloneable { string name; List<int32> marks; }

    val first = Person { name = "Ada", marks = [1, 2] };
    val second = first.clone(); // With a name and a list of its own.

This works for everything that a plain copy copies, for [`string`](#string), [`List`](core.collections.md#list), [`Map`](core.collections.md#map), [`Set`](core.collections.md#set)
and `own` pointers, and for other types with this interface. It does not for raw pointers,
`*var` and types with a destructor, where only the program can know what a copy means.

- `Self clone()`

  A second value that shares nothing with this one that can change.

### Number

```tempra declaration
interface Number : Ordered, Equatable, Copyable
```

Numbers. In generic code this allows `+`, `-`, `*`, `/`, `%`, `<` and the
like, `cast`, and literals from 0 to 127.

### Integer

```tempra declaration
interface Integer : Number
```

Numbers without a fraction. This also allows `&`, `|`, `^`, `~`, shifts,
`+%`, `-%`, `*%` and `truncate`.

### Real

```tempra declaration
interface Real : Number
```

Numbers with a fraction. This also allows literals such as `0.5`.

### Iterable

```tempra declaration
interface Iterable<Item>
```

Gives one item after the other. A `for` loop works on types with this.

- `?Item next() var`

  Returns null when there are no more.

### Sequence

```tempra declaration
interface Sequence<Item>
```

Values that have their items next to each other in memory, such as [`List`](core.collections.md#list). They can be
used wherever a slice can: `list[2]`, `list[1..]`, `for (x in list)`, and as an
argument for a `[]Item`.

- `[]Item view()`

### VarSequence

```tempra declaration
interface VarSequence<Item> : Sequence<Item>
```

The same for items that can be changed, as in `list[2] = x` and `for (var x in list)`.

- `[]var Item varView() var`

### Sendable

```tempra declaration
interface Sendable
```

Values that other threads can use. The compiler knows this for most types: it is so if
all fields are `Sendable`, and raw pointers are not. A type that takes care of its raw
pointers itself can say `unsafe Sendable`. The types in its `<...>` still count.

### ThreadSafe

```tempra declaration
interface ThreadSafe : Sendable
```

Values that several threads can use and change at once, such as [`Atomic`](std.atomics.md#atomic) and [`Locked`](std.threads.md#locked).
The compiler cannot check that, so a type has to say `unsafe ThreadSafe`.

### Owned

```tempra declaration
interface Owned
```

Values that contain all that they need, so they can be kept for any time. The compiler
knows this for every type: [`string`](#string) is one, and `str` is not, because it points to
letters somewhere else.

### exchange

```tempra declaration
T exchange<T>(var T place, own T value)
```

Puts another value in a place, and returns the one that was there.

### moveToHeap

```tempra declaration
own *T moveToHeap<T>(own T value)
```

Puts a value into memory of its own. That works for every type, while `new` needs a
constructor or a literal.

### giveUp

```tempra declaration
unsafe raw *var T giveUp<T>(own *T pointer)
```

Lets nobody own what the pointer leads to, for example to give it to C. [`takeBack`](#takeback)
turns the result into a pointer that owns it again.

### takeBack

```tempra declaration
unsafe own *T takeBack<T>(raw *var T pointer)
```

Makes a pointer own again what [`giveUp`](#giveup) handed out. This is unsafe, because nobody checks
that it came from there and happens only once.

### CppError

```tempra declaration
enum CppError
{
    Exception(string message),
}
```

What a function of C++ gives instead of a value when it throws, if its header is imported
with `throws`.

### System

```tempra declaration
enum System
{
    Linux,
    MacOs,
    Windows,
    Web,
    None,
}
```

The system that a program runs on. It is `.None` for a machine without one, and `.Web` in a browser.

- `bool isLikeLinux`

  Whether the functions of C take the same numbers as on Linux, which holds for the web too.

### Architecture

```tempra declaration
enum Architecture
{
    X64,
    Arm64,
    Wasm32,
    X86, // The older kind of X64, with 32 bits.
    Arm32,
}
```

The kind of processor.

- `int32 addressBits`

  How many bits an address has, and with it `usize`.

### Optimization

```tempra declaration
enum Optimization
{
    None,
    Some,     // -O1.
    More,     // -O2.
    Most,     // -O3.
    Small,    // -Os.
    Smallest, // -Oz.
}
```

How much the compiler works on speed or size. Without an option, this is `.None`.

### Target

```tempra declaration
struct Target
```

What the program is built for.

- `System system`

  Which one it runs on.

- `Architecture architecture`

  Which processor it runs on.

- `Optimization optimization`

  What was asked for on the command line.

- `bool checksOverflow`

  Whether the program stops when a number gets too large for its type.

- `bool isAndroid = false`

  The system in Android is Linux, but its apps cannot do everything that programs do.

- `bool isProgram = true`

  Whether this makes a program, and not a library or an object file for another one.

### TrapInfo

```tempra declaration
ref struct TrapInfo
```

What a function with `@trapHandler` gets when a check fails.

- `str message`

  What went wrong, in words.

- `str fileName`

  The file with the check that failed.

- `uint32 line`

  The line in the file, counted from 1.

- `uint32 column`

  The place in the line, counted from 1.

### TypeKind

```tempra declaration
enum TypeKind
{
    Bool,
    Integer,
    Float,
    Character,
    Struct,
    Enum,
    Pointer,
    Slice,
    Array,
    Optional,
    Function,
    Interface,
    Union,
    Vector,
    Other,
}
```

What kind of type [`TypeInfo`](#typeinfo) is about.

### TypeInfo

```tempra declaration
ref struct TypeInfo
```

What `typeInfo<T>()` gives.

- `TypeKind kind`

  What the other fields mean depends on this.

- `str name`

  As it is written in code.

- `usize size`

  How many bytes a value takes.

- `usize alignment`

  What the address of a value is a multiple of.

- `uint32 bits`

  Of a number or character.

- `[]FieldInfo fields`

  Of a struct or union.

- `[]VariantInfo variants`

  Of an enum.

- `bool isCopyable`

  Whether a plain copy of its bytes is a second value.

### FieldInfo

```tempra declaration
ref struct FieldInfo
```

A field of a struct. In a `comptime for`, `field.Type` is its type,
`field.of(pointer)` turns a pointer to the struct into one to the field, and
`field.getDefault()` is the value that it has if a literal leaves it out.

- `str name`

  As it is written in the struct.

- `str typeName`

  The name of its type.

- `usize offset`

  How many bytes of the struct come before it.

- `bool isPublic`

  Whether everyone can use it.

- `bool hasDefault`

  Whether a literal can leave it out.

### VariantInfo

```tempra declaration
ref struct VariantInfo
```

One of the values that an enum can have.

- `str name`

  As it is written in the enum.

- `int128 number`

  The number that stands for it.

- `usize dataCount`

  How many values come with it.

## Memory

### Space

```tempra declaration
union Space<T>
```

Memory for a value that is not there yet. Whoever puts one in has to take it out again,
because nobody else does.

- `T value`

  What is in the memory, once somebody put it there.

### copyMemory

```tempra declaration
unsafe void copyMemory(raw *var void to, raw *void from, usize size)
```

Copies bytes. The two places may overlap.

## Hash codes

### mixHash

```tempra declaration
uint64 mixHash(uint64 first, uint64 second)
```

Puts two numbers into one. Every bit of the result depends on every bit of both.

## Text

### string

```tempra declaration
struct string : unsafe Sendable, TextWriter, Formattable, Cloneable, Hashable, Ordered, VarSequence<char8>
```

Text that has its own memory and can grow. A literal needs none until the
text changes.

- `this(str text)`

  A copy of a text.

- `string clone()`

  A second text with the same letters.

- `usize length`

  How many bytes the text has.

- `bool isEmpty`

  Whether there is nothing in it.

- `str view()`

  The whole text, borrowed. That happens by itself where a `str` is wanted.

- `[]var char8 varView() var`

  The bytes of the text, which can be changed.

- `void reserve(usize length) var`

  Makes space for a text with this many bytes.

- `void append(str text) var`

  Adds a text at the end.

- `void appendCharacter(char32 character) var`

  Adds one letter in UTF-8.

- `void shorten(usize length) var`

  Removes the bytes from this position on.

- `void clear() var`

  Removes everything. The memory stays, for what comes next.

- `void writeText(str text) var`

  The same as `append`, so that everything that writes to a [`TextWriter`](#textwriter) can write here.

- `void format(*var TextWriter writer, FormatOptions options)`

  Lets a `string` stand in braces.

- `bool operator ==(string other)`

  Whether both have the same bytes.

- `uint64 hash()`

  Lets a `string` be a key in a map.

- `Order operator <=>(string other)`

  Compares like [`compareTexts`](#comparetexts).

### compareTexts

```tempra declaration
Order compareTexts(str left, str right)
```

Which text comes first, by the numbers of their bytes.

## Text formatting

### TextWriter

```tempra declaration
interface TextWriter
```

Where text can go. A writer that can fail remembers that, and tells it
when it is asked at the end.

- `void writeText(str text) var`

- `void write(Format text) var`

  Writes a text with values in it, such as `writer.write("({x}, {y})")`.

### Formattable

```tempra declaration
interface Formattable
```

Values that can stand in braces in a text. The built-in types can, too.

A struct that has no `format` of its own gets one that writes its fields, and an enum
one that writes its data:

    struct Point : Formattable { int32 x; int32 y; }
    enum Shape : Formattable { Circle(float64 radius), Line(Point start, Point end), None }

    val point = Point { x = 1, y = 2 };
    string text = "{point}"; // Point { x = 1, y = 2 }
    Shape shape = .Circle(1.5);
    string other = "{shape}"; // Circle(radius = 1.5)

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes the value. What stands behind the `:` in the braces is in `options`.

### Alignment

```tempra declaration
enum Alignment
{
    Default,
    Left,
    Center,
    Right,
    Zeros, // To the right, with zeros between the sign and the digits.
}
```

Where a text stands in the space that is reserved for it.

### Notation

```tempra declaration
enum Notation
{
    Default,
    Hexadecimal,
    Binary,
    Scientific,
}
```

How a number is written.

### FormatOptions

```tempra declaration
struct FormatOptions
```

What follows the `:` in braces.

- `Alignment alignment = .Default`

  `<`, `^` and `>`, or a 0 in front of the width.

- `Notation notation = .Default`

  `x`, `b` or `e` at the end.

- `uint32 width = 0`

  The text takes at least this many letters.

- `int32 precision = -1`

  Below zero if there is none.

### FormatPart

```tempra declaration
enum FormatPart
{
    Text(str text),
    Word(str text, FormatOptions options),
    Signed(int128 value, FormatOptions options),
    Unsigned(uint128 value, FormatOptions options),
    Real(float64 value, int32 mantissaDigits, int32 lowestExponent, FormatOptions options), // With how many binary digits its type has, and the power of 2 that is its smallest number.
    Character(char32 value, FormatOptions options),
    Byte(char8 value, FormatOptions options),
    Value(*Formattable value, FormatOptions options),
    Nested(Format format),
}
```

A piece of a text with values in it.

- `void writeTo(*var TextWriter writer)`

  Writes this piece.

### Format

```tempra declaration
ref struct Format
```

A text with values in it, such as "{name} is {age}". It is written when
`writeTo` is called, without a copy of the whole text.

- `void writeTo(*var TextWriter writer)`

  Writes the whole text to anything that takes text.

### enumValueName

```tempra declaration
str enumValueName<E : Copyable>(E value)
```

The name of the value of an enum without data.

### writePadded

```tempra declaration
void writePadded(*var TextWriter writer, str text, FormatOptions options, Alignment usualAlignment)
```

Text with spaces around it, up to a width.
