# std.json

Reads and writes JSON.

```tempra
import std.console;
import std.json;

struct Settings
{
    public string title;
    public int32 width = 800;
    public List<string> recentFiles = [];
}

!void main()
{
    val text = """
        {{ "title": "Stock", "recentFiles": ["a.txt"] }}
        """;
    val settings = try json.read<Settings>(text);
    console.printLine("{settings.title} is {settings.width} wide.");
    console.printLine(json.write(settings));
}
```
```text
Stock is 800 wide.
{"title":"Stock","width":800,"recentFiles":["a.txt"]}
```

That works for numbers, `bool`, `char32`, `string`, optionals, arrays, lists, sets, maps with
`string` as the key, owned pointers, enums without data, and structs of all these. A field
that is missing in the text gets its default, or null. Fields that the struct does not have
are skipped. A name that Tempra needs for itself gets an `_` at its end: `type_` is written as
`type`. For JSON of any shape there is [`json.Value`](#value).

| Name | What it is |
|---|---|
| [`Error`](#error) | What is wrong with a text, and where. |
| [`describe`](#describe) | The error in words, such as "line 2, column 5: expected `,`". |
| [`Value`](#value) | JSON of any shape. |
| [`write`](#write) | Writes a value as JSON. |
| [`read`](#read) | Reads JSON. |

### Error

```tempra declaration
enum Error
{
    Invalid(uint32 line, uint32 column, string message),
}
```

What is wrong with a text, and where.

### describe

```tempra declaration
string describe(this Error error)
```

The error in words, such as "line 2, column 5: expected `,`".

### Value

```tempra declaration
enum Value
{
    Null,
    Bool(bool value),
    Integer(int64 value), // A number without a fraction or exponent that fits.
    Number(float64 value),
    Text(string text),
    Array(List<Value> items),
    Object(Map<string, Value> members),
}
```

JSON of any shape.

    val value = try json.read<json.Value>(text);
    val name = value.get("name") ?? return;
    console.printLine(name.asText() ?? "no text");

- `?*Value get(str name)`

  A member of an object. Null if this is no object, or has no such member.

- `?*Value at(usize index)`

  An item of an array. Null if this is no array, or has less items.

- `bool isNull()`

  Whether this is `null`, and not something else.

- `?bool asBool()`

  True or false. Null if this is something else.

- `?int64 asInteger()`

  A number without a fraction. Null if this is something else.

- `?float64 asNumber()`

  Any number.

- `?str asText()`

  A text. Null if this is something else.

## Writing

### write

```tempra declaration
string write<T>(T value, uint32 indent = 0)
```

Writes a value as JSON. With an indent, everything gets a line of its own, with that many
spaces for each level. Numbers that JSON does not have, such as [`math.infinity`](std.math.md#infinity), become null.

## Reading

### read

```tempra declaration
Error!T read<T>(str text)
```

Reads JSON. Everything that is not exactly as the standard says is an error, and so is a
member that is there twice.
