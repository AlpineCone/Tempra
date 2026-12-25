# core.texts

Functions for text. They need no import, and work on `string` and `str`. Those that return a
`str` copy nothing: the result is a part of the text that they were called on.

```tempra
import std.console;

void main()
{
    val line = "  name = Ada Lovelace  ";
    val parts = line.cut("=") ?? return;
    console.printLine("[{parts.before.trim()}] [{parts.after.trim()}]");
    for (word in "one two".words())
    {
        console.print("{word.toUpper()} ");
    }
    val count = "12".parse<int32>() catch (_) 0;
    console.printLine("{count + 1}");
}
```
```text
[name] [Ada Lovelace]
ONE TWO 13
```

Text is UTF-8. Positions and lengths count bytes, and [`characters`](#characters) goes over whole letters.

| Name | What it is |
|---|---|
| [`startsWith`](#startswith) | Whether the text begins with this one. |
| [`endsWith`](#endswith) | Whether the text ends with this one. |
| [`find`](#find) | Where the wanted text begins for the first time, or null. |
| [`findLast`](#findlast) | Where the wanted text begins for the last time, or null. |
| [`contains`](#contains) | Whether the wanted text is somewhere in this one. |
| [`equalsIgnoringCase`](#equalsignoringcase) | Whether both are the same when 'A' and 'a' count as equal. |
| [`toLower`](#tolower) | A copy of the text in which the letters 'A' to 'Z' are small. |
| [`toUpper`](#toupper) | A copy of the text in which the letters 'a' to 'z' are capital. |
| [`replace`](#replace) | A copy of the text with something else in all places where the old text is. |
| [`repeat`](#repeat) | The text as often as this in a row. |
| [`join`](#join) | One text out of many, with a separator between them. |
| [`isSpace`](#isspace) | Whether this is a space, a tab or the end of a line. |
| [`isDigit`](#isdigit) | Whether this is one of '0' to '9'. |
| [`isLetter`](#isletter) | Whether this is one of 'a' to 'z' and 'A' to 'Z'. |
| [`isUpper`](#isupper) | Whether this is one of 'A' to 'Z'. |
| [`isLower`](#islower) | Whether this is one of 'a' to 'z'. |
| [`toLower`](#tolower) | The small letter for one of 'A' to 'Z', and everything else as it is. |
| [`toUpper`](#toupper) | The capital letter for one of 'a' to 'z', and everything else as it is. |
| [`trim`](#trim) | The text without the spaces and ends of lines around it. |
| [`trimStart`](#trimstart) | The text without the spaces and ends of lines in front of it. |
| [`trimEnd`](#trimend) | The text without the spaces and ends of lines behind it. |
| [`appendWide`](#appendwide) | Adds a text in UTF-16. |
| [`CutText`](#cuttext) | The two sides of a separator. |
| [`cut`](#cut) | Cuts at the first separator. |
| [`cutLast`](#cutlast) | Cuts at the last separator. |
| [`split`](#split) | Gives what is between the separators, for a loop. |
| [`TextParts`](#textparts) | What `split` gives. |
| [`lines`](#lines) | Gives each line without its end, which is "\n" or "\r\n". |
| [`TextLines`](#textlines) | What `lines` gives. |
| [`words`](#words) | Gives what is between spaces and ends of lines. |
| [`TextWords`](#textwords) | What `words` gives. |
| [`characters`](#characters) | Gives each code point. |
| [`TextCharacters`](#textcharacters) | What `characters` gives. |
| [`isUtf8`](#isutf8) | Whether all of the text is UTF-8. |
| [`bytes`](#bytes) | The bytes of a text. |
| [`asText`](#astext) | Uses bytes as a text. |
| [`NumberError`](#numbererror) | Why a text is no number. |
| [`parse`](#parse) | Reads a number, such as "-12" or "6.02e23". |

## Texts

### startsWith

```tempra declaration
bool startsWith(this str text, str start)
```

Whether the text begins with this one.

### endsWith

```tempra declaration
bool endsWith(this str text, str ending)
```

Whether the text ends with this one.

### find

```tempra declaration
?usize find(this str text, str wanted)
```

Where the wanted text begins for the first time, or null.

### findLast

```tempra declaration
?usize findLast(this str text, str wanted)
```

Where the wanted text begins for the last time, or null.

### contains

```tempra declaration
bool contains(this str text, str wanted)
```

Whether the wanted text is somewhere in this one.

### equalsIgnoringCase

```tempra declaration
bool equalsIgnoringCase(this str text, str other)
```

Whether both are the same when 'A' and 'a' count as equal. This is only about the
letters of ASCII.

### toLower

```tempra declaration
string toLower(this str text)
```

A copy of the text in which the letters 'A' to 'Z' are small.

### toUpper

```tempra declaration
string toUpper(this str text)
```

A copy of the text in which the letters 'a' to 'z' are capital.

### replace

```tempra declaration
string replace(this str text, str old, str replacement)
```

A copy of the text with something else in all places where the old text is.

### repeat

```tempra declaration
string repeat(this str text, usize count)
```

The text as often as this in a row.

### join

```tempra declaration
string join(this []str texts, str separator)
```

One text out of many, with a separator between them.

    ["a", "b"].join(", ") == "a, b"

```tempra declaration
string join(this []string texts, str separator)
```

The same for texts that own their memory, such as a `List<string>`.

## Letters

### isSpace

```tempra declaration
bool isSpace(this char8 letter)
```

Whether this is a space, a tab or the end of a line.

### isDigit

```tempra declaration
bool isDigit(this char8 letter)
```

Whether this is one of '0' to '9'.

### isLetter

```tempra declaration
bool isLetter(this char8 letter)
```

Whether this is one of 'a' to 'z' and 'A' to 'Z'.

### isUpper

```tempra declaration
bool isUpper(this char8 letter)
```

Whether this is one of 'A' to 'Z'.

### isLower

```tempra declaration
bool isLower(this char8 letter)
```

Whether this is one of 'a' to 'z'.

### toLower

```tempra declaration
char8 toLower(this char8 letter)
```

The small letter for one of 'A' to 'Z', and everything else as it is.

### toUpper

```tempra declaration
char8 toUpper(this char8 letter)
```

The capital letter for one of 'a' to 'z', and everything else as it is.

## Taking apart

### trim

```tempra declaration
str trim(this str text)
```

The text without the spaces and ends of lines around it.

### trimStart

```tempra declaration
str trimStart(this str text)
```

The text without the spaces and ends of lines in front of it.

### trimEnd

```tempra declaration
str trimEnd(this str text)
```

The text without the spaces and ends of lines behind it.

### appendWide

```tempra declaration
void appendWide(this var string text, []char16 units)
```

Adds a text in UTF-16. What is wrong in it becomes U+FFFD.

### CutText

```tempra declaration
ref struct CutText
```

The two sides of a separator.

- `str before`

  What is in front of the separator.

- `str after`

  What is behind the separator.

### cut

```tempra declaration
?CutText cut(this str text, str separator) from text
```

Cuts at the first separator. Null if there is none.

    val parts = "name=value=more".cut("=") ?? return;
    // parts.before is "name", and parts.after is "value=more".

### cutLast

```tempra declaration
?CutText cutLast(this str text, str separator) from text
```

Cuts at the last separator. Null if there is none.

### split

```tempra declaration
TextParts split(this str text, str separator) from text, separator
```

Gives what is between the separators, for a loop. There is one part more than there
are separators, and parts can be empty.

    for (part in "1,2,3".split(",")) { ... }

### TextParts

```tempra declaration
ref struct TextParts : Iterable<str>
```

What [`split`](#split) gives. A `for` loop goes over the parts.

- `?str next() var`

  The next part, or null after the last one.

### lines

```tempra declaration
TextLines lines(this str text)
```

Gives each line without its end, which is "\n" or "\r\n". There is no empty line
after the last end.

### TextLines

```tempra declaration
ref struct TextLines : Iterable<str>
```

What [`lines`](#lines) gives. A `for` loop goes over the lines.

- `?str next() var`

  The next line, or null after the last one.

### words

```tempra declaration
TextWords words(this str text)
```

Gives what is between spaces and ends of lines. No part is empty.

### TextWords

```tempra declaration
ref struct TextWords : Iterable<str>
```

What [`words`](#words) gives. A `for` loop goes over the words.

- `?str next() var`

  The next word, or null after the last one.

### characters

```tempra declaration
TextCharacters characters(this str text)
```

Gives each code point. Bytes that are not UTF-8 give the replacement character U+FFFD.

### TextCharacters

```tempra declaration
ref struct TextCharacters : Iterable<char32>
```

What [`characters`](#characters) gives. A `for` loop goes over the characters.

- `?char32 next() var`

  The next character, or null after the last one.

### isUtf8

```tempra declaration
bool isUtf8(this str text)
```

Whether all of the text is UTF-8.

### bytes

```tempra declaration
[]uint8 bytes(this str text)
```

The bytes of a text.

### asText

```tempra declaration
str asText(this []uint8 bytes)
```

Uses bytes as a text. [`isUtf8`](#isutf8) tells whether they are one.

## Reading numbers

### NumberError

```tempra declaration
enum NumberError : Formattable
{
    Empty,
    WrongCharacter(usize position),
    TooLarge,
}
```

Why a text is no number.

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes a short sentence for people, without a point.

### parse

```tempra declaration
NumberError!N parse<N : Number>(this str text)
```

Reads a number, such as "-12" or "6.02e23". All of the text must belong to it. A type
with a fraction gets the number that is nearest, and reads "inf" and "nan" as well.

The number can look as it does in code: "0x1F", "0b101", "0o17" and "1_000_000" are good.

    val count = "12".parse<int32>() catch (_) 0;

```tempra declaration
NumberError!I parse<I : Integer>(this str text, uint32 radix)
```

Reads a whole number in another base from 2 to 36, such as "ff" with base 16. There is
no prefix such as "0x", and no `_`.
