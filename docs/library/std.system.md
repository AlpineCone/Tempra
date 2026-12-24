# std.system

What the systems do in different ways. Most programs need only the modules that are
built on this one, such as [`std.files`](std.files.md).

[`SystemError`](#systemerror) is the error that those modules give. In a text, it says in words what went
wrong:

```tempra
import std.console;
import std.files;
import std.system;

void main()
{
    val text = files.readText("missing.txt") catch (error)
    {
        val isExpected = error == system.SystemError.NotFound;
        console.printLine("{isExpected}: {error}");
        return;
    };
}
```
```text
true: it does not exist
```

| Name | What it is |
|---|---|
| [`standardInput`](#standardinput) | The number of the input, as `readInC` and others want it. |
| [`standardOutput`](#standardoutput) | The number of the output, for `writeAll`. |
| [`standardErrorOutput`](#standarderroroutput) | The number of the error output, for `writeAll`. |
| [`standardHandle`](#standardhandle) | The handle of the input, the output or the error output on Windows. |
| [`writeAll`](#writeall) | Writes all of the text to the output or the error output, exactly as it is. |
| [`SystemError`](#systemerror) | Why the system refused something. |
| [`lastError`](#lasterror) | Why the last call to the system failed. |
| [`errorFromNumber`](#errorfromnumber) | What a value of `errno` means on Linux or macOS. |
| [`lastErrorNumber`](#lasterrornumber) | `errno` of C on Linux and macOS, and the last error of Windows. |
| [`clearLastError`](#clearlasterror) | Sets `errno` to 0, for the functions of C that report errors only there. |
| [`wasInterrupted`](#wasinterrupted) | Whether a signal came in between on Linux or macOS, so that the call has to be repeated. |
| [`CText`](#ctext) | A text with a zero at the end, as C wants it. |
| [`textFromC`](#textfromc) | A text from C, which ends in front of the first zero. |
| [`WideText`](#widetext) | A text as Windows wants it, in UTF-16 with a zero at the end. |
| [`SystemBuffer`](#systembuffer) | Memory for a structure of the system, which is read by the positions of its fields. |

### standardInput

```tempra declaration
int32 standardInput
```

The number of the input, as `readInC` and others want it.

### standardOutput

```tempra declaration
int32 standardOutput
```

The number of the output, for [`writeAll`](#writeall).

### standardErrorOutput

```tempra declaration
int32 standardErrorOutput
```

The number of the error output, for [`writeAll`](#writeall).

### standardHandle

```tempra declaration
isize standardHandle(int32 number)
```

The handle of the input, the output or the error output on Windows.

### writeAll

```tempra declaration
bool writeAll(int32 file, str text)
```

Writes all of the text to the output or the error output, exactly as it is. Returns
false if that fails.

## Errors

### SystemError

```tempra declaration
enum SystemError : Formattable
{
    NotFound,
    NotAllowed,
    AlreadyExists,
    IsFolder,
    NotAFolder,
    NotEmpty,
    NoSpace,
    InUse,
    WrongName,
    Other(int32 code), // The number that the system gives this.
}
```

Why the system refused something. In a text, it stands for a few words that a person
can understand, such as "it does not exist".

- `void format(*var TextWriter writer, FormatOptions options)`

  Writes the few words.

### lastError

```tempra declaration
SystemError lastError()
```

Why the last call to the system failed. This must be asked right after it.

### errorFromNumber

```tempra declaration
SystemError errorFromNumber(int32 code)
```

What a value of `errno` means on Linux or macOS.

### lastErrorNumber

```tempra declaration
int32 lastErrorNumber()
```

`errno` of C on Linux and macOS, and the last error of Windows.

### clearLastError

```tempra declaration
void clearLastError()
```

Sets `errno` to 0, for the functions of C that report errors only there.

### wasInterrupted

```tempra declaration
bool wasInterrupted()
```

Whether a signal came in between on Linux or macOS, so that the call has to be repeated.

## Texts for systems

### CText

```tempra declaration
struct CText
```

A text with a zero at the end, as C wants it.

- `SystemError!this(str text)`

  Fails with `WrongName` if the text has a zero in it.

- `raw *char8 pointer`

  Where the text begins, for as long as this exists.

### textFromC

```tempra declaration
unsafe str textFromC(raw *char8 start)
```

A text from C, which ends in front of the first zero.

### WideText

```tempra declaration
struct WideText
```

A text as Windows wants it, in UTF-16 with a zero at the end.

- `SystemError!this(str text)`

  Fails with `WrongName` if the text has a zero in it.

- `raw *char16 pointer`

  Where the text begins, for as long as this exists.

- `[]char16 view()`

  All units, with the zero at the end.

- `raw *var char16 varPointer() var`

  The same, for the functions that change the text.

### SystemBuffer

```tempra declaration
struct SystemBuffer : unsafe Sendable
```

Memory for a structure of the system, which is read by the positions of its fields.

- `[80]uint64 words = [0; 80]`

  The bytes. The first one is at position 0.

- `uint64 numberAt(usize position, uint32 size)`

  The number with `size` bytes that starts at a position. All systems here store the
  lowest byte first.
