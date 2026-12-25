# std.encoding

Bytes as text that survives everywhere, and back.

```tempra
import std.console;
import std.encoding;

void main()
{
    val text = encoding.toBase64("Hello, world".bytes());
    console.printLine(text);
    val bytes = encoding.fromBase64(text) ?? return;
    console.printLine("{bytes[..].asText()} {encoding.toHex(bytes[..3])}");
}
```
```text
SGVsbG8sIHdvcmxk
Hello, world 48656c
```

| Name | What it is |
|---|---|
| [`toBase64`](#tobase64) | Writes three bytes as four letters, as mails and web pages have pictures in them. |
| [`toBase64ForUrl`](#tobase64forurl) | The same with `-` and `_`, and without `=` at the end, for addresses and file names. |
| [`fromBase64`](#frombase64) | Reads what `toBase64` or `toBase64ForUrl` has written. |
| [`toHex`](#tohex) | Writes each byte as two digits from `0` to `f`. |
| [`fromHex`](#fromhex) | Reads two digits for each byte, in large or small letters. |

### toBase64

```tempra declaration
string toBase64([]uint8 bytes)
```

Writes three bytes as four letters, as mails and web pages have pictures in them.

### toBase64ForUrl

```tempra declaration
string toBase64ForUrl([]uint8 bytes)
```

The same with `-` and `_`, and without `=` at the end, for addresses and file names.

### fromBase64

```tempra declaration
?List<uint8> fromBase64(str text)
```

Reads what [`toBase64`](#tobase64) or [`toBase64ForUrl`](#tobase64forurl) has written. Spaces and line ends do not count.
Null if there is something else in the text.

### toHex

```tempra declaration
string toHex([]uint8 bytes)
```

Writes each byte as two digits from `0` to `f`.

### fromHex

```tempra declaration
?List<uint8> fromHex(str text)
```

Reads two digits for each byte, in large or small letters. Null if there is something else
in the text, or if a digit is missing.
