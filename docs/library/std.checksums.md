# std.checksums

Short numbers that tell whether data is still the same.

```tempra
import std.checksums;
import std.console;
import std.encoding;

void main()
{
    console.printLine("{checksums.crc32("Hello".bytes()):x}");
    console.printLine(encoding.toHex(checksums.sha256("Hello".bytes())[..]));
}
```
```text
f7d18982
185f8db32271fe25f561a6fc938b2e264306ec304eda518007d1764826381969
```

[`crc32`](#crc32) is fast and finds accidents, such as a broken download. Nobody can find other data
with the same SHA-256, so that one also shows whether somebody has changed the data. Neither
is good for keeping passwords, because they are too fast for that.

| Name | What it is |
|---|---|
| [`crc32`](#crc32) | The checksum that ZIP files, PNG pictures and networks have. |
| [`Crc32`](#crc32-1) | The same for data that comes in parts. |
| [`sha256`](#sha256) | The checksum SHA-256 with its 32 bytes. |
| [`Sha256`](#sha256-1) | The same for data that comes in parts, such as a large file. |

### crc32

```tempra declaration
uint32 crc32([]uint8 bytes)
```

The checksum that ZIP files, PNG pictures and networks have.

### Crc32

```tempra declaration
struct Crc32
```

The same for data that comes in parts.

- `void add([]uint8 bytes) var`

  Counts in the next part.

- `uint32 result()`

  The checksum of all parts until now.

### sha256

```tempra declaration
[32]uint8 sha256([]uint8 bytes)
```

The checksum SHA-256 with its 32 bytes. [`encoding.toHex`](std.encoding.md#tohex) writes it as people know it.

### Sha256

```tempra declaration
struct Sha256
```

The same for data that comes in parts, such as a large file.

- `void add([]uint8 bytes) var`

  Counts in the next part.

- `[32]uint8 result()`

  The checksum of all parts until now.
