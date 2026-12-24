# std.files

Files and folders. For parts of paths, there is [`std.paths`](std.paths.md).

```tempra
import std.console;
import std.files;

!void main()
{
    try files.writeText("notes.txt", "first\nsecond\n");
    try files.appendText("notes.txt", "third\n");
    val text = try files.readText("notes.txt");
    for (i, line in text.lines())
    {
        console.printLine("{i + 1}: {line}");
    }
    try files.delete("notes.txt");

    val missing = files.readText("notes.txt") catch (error)
    {
        console.printLine("Cannot read it, because {error}.");
        return;
    };
}
```
```text
1: first
2: second
3: third
Cannot read it, because it does not exist.
```

| Name | What it is |
|---|---|
| [`FileError`](#fileerror) | Why something with a file failed. |
| [`readText`](#readtext) | All of the text in a file. |
| [`readBytes`](#readbytes) | All bytes of a file. |
| [`writeText`](#writetext) | Creates a file with this text, or replaces what is in the one that is there. |
| [`writeBytes`](#writebytes) | The same for bytes. |
| [`appendText`](#appendtext) | Adds a text to the end of a file, which is created if it is not there. |
| [`OpenMode`](#openmode) | What a file is opened for. |
| [`open`](#open) | Opens a file. |
| [`File`](#file) | A file that is open. |
| [`FileWriter`](#filewriter) | Writes many small texts to a file, and collects them so that this is fast. |
| [`FileKind`](#filekind) | What a path leads to. |
| [`FileInformation`](#fileinformation) | What `information` knows about a file or folder. |
| [`information`](#information) | What the system knows about a file or folder. |
| [`exists`](#exists) | Whether there is a file or folder with this path. |
| [`isFile`](#isfile) | Whether there is a file with this path. |
| [`isFolder`](#isfolder) | Whether there is a folder with this path. |
| [`delete`](#delete) | Deletes a file. |
| [`move`](#move) | Gives a file or folder another path on the same disk. |
| [`copy`](#copy) | Copies the bytes of a file, and replaces the one that is there. |
| [`createFolder`](#createfolder) | Creates a folder in one that exists. |
| [`createFolders`](#createfolders) | Creates a folder and all around it that are missing. |
| [`deleteEmptyFolder`](#deleteemptyfolder) | Deletes a folder that has nothing in it. |
| [`deleteFolder`](#deletefolder) | Deletes a folder and everything in it, for good. |
| [`currentFolder`](#currentfolder) | The folder that paths start from if they do not say otherwise. |
| [`FolderEntry`](#folderentry) | A file or folder in another folder. |
| [`entries`](#entries) | Reads what is in a folder, without what is in the folders there. |

### FileError

```tempra declaration
type FileError = system.SystemError
```

Why something with a file failed. The cases are those of [`system.SystemError`](std.system.md#systemerror).

## Whole files

### readText

```tempra declaration
FileError!string readText(str path)
```

All of the text in a file.

    val text = try files.readText("notes.txt");
    for (line in text.lines()) { ... }

### readBytes

```tempra declaration
FileError!List<uint8> readBytes(str path)
```

All bytes of a file.

### writeText

```tempra declaration
FileError!void writeText(str path, str text)
```

Creates a file with this text, or replaces what is in the one that is there.

### writeBytes

```tempra declaration
FileError!void writeBytes(str path, []uint8 bytes)
```

The same for bytes.

### appendText

```tempra declaration
FileError!void appendText(str path, str text)
```

Adds a text to the end of a file, which is created if it is not there.

## Open files

### OpenMode

```tempra declaration
enum OpenMode
{
    Read,      // The file must exist.
    Write,     // Creates the file, or empties the one that is there.
    Append,    // Creates the file, or adds to the end of the one that is there.
    CreateNew, // Fails with 'AlreadyExists' if there is a file.
    Change,    // Reads and writes a file that exists.
}
```

What a file is opened for.

### open

```tempra declaration
FileError!File open(str path, OpenMode mode = .Read)
```

Opens a file. It is closed when the variable ends.

### File

```tempra declaration
struct File
```

A file that is open. It is closed when the variable ends.

- `unsafe this(isize handle)`

  Uses a file that something else opened: a descriptor on Linux and macOS, and a handle
  on Windows. Nobody else may close it.

- `isize systemHandle`

  What the system calls the file: a descriptor on Linux and macOS, and a handle on
  Windows.

- `FileError!usize read([]var uint8 buffer) var`

  Fills the buffer from the start with what comes next. Returns how many bytes that
  were, which is 0 at the end of the file and may be fewer than there is room for.

- `FileError!string readText() var`

  All of the text that comes until the end.

- `FileError!void write([]uint8 bytes) var`

  Writes all of the bytes.

- `FileError!void writeText(str text) var`

  Writes all of the text.

- `FileError!uint64 position() var`

  Where the next byte is read or written.

- `FileError!void moveTo(uint64 newPosition) var`

  Goes to a byte of the file, counted from the start. The next `read` or `write` begins there.

- `FileError!uint64 size() var`

  How many bytes the file has.

- `FileError!void writeToDisk() var`

  Waits until everything that was written is on the disk. Without this it can be lost
  when the power fails, and not when the program ends.

### FileWriter

```tempra declaration
struct FileWriter : TextWriter
```

Writes many small texts to a file, and collects them so that this is fast. `finish` has
to be called at the end, and tells whether something failed.

    var writer = files.FileWriter(try files.open("list.txt", .Write));
    writer.write("{name}: {count}\n");
    try writer.finish();

- `this(own File file)`

  Takes over a file that is open for writing.

- `void writeText(str text) var`

  Adds a text to what is waiting. A problem shows up in `finish`.

- `FileError!void finish() var`

  Writes what is still waiting, and gives the first error that there was.

## What is there

### FileKind

```tempra declaration
enum FileKind
{
    File,
    Folder,
    Other,
}
```

What a path leads to.

### FileInformation

```tempra declaration
struct FileInformation
```

What [`information`](#information) knows about a file or folder.

- `FileKind kind`

  Whether it is a file or a folder.

- `uint64 size`

  In bytes.

- `time.Time changedAt`

  When something in it changed for the last time.

### information

```tempra declaration
FileError!FileInformation information(str path)
```

What the system knows about a file or folder. This follows links.

### exists

```tempra declaration
bool exists(str path)
```

Whether there is a file or folder with this path.

### isFile

```tempra declaration
bool isFile(str path)
```

Whether there is a file with this path.

### isFolder

```tempra declaration
bool isFolder(str path)
```

Whether there is a folder with this path.

## Changing folders

### delete

```tempra declaration
FileError!void delete(str path)
```

Deletes a file. There is no way back.

### move

```tempra declaration
FileError!void move(str oldPath, str newPath)
```

Gives a file or folder another path on the same disk. A file that has the new path
already is replaced.

### copy

```tempra declaration
FileError!void copy(str sourcePath, str targetPath)
```

Copies the bytes of a file, and replaces the one that is there.

### createFolder

```tempra declaration
FileError!void createFolder(str path)
```

Creates a folder in one that exists.

### createFolders

```tempra declaration
FileError!void createFolders(str path)
```

Creates a folder and all around it that are missing. It is no error if the folder is
there already.

### deleteEmptyFolder

```tempra declaration
FileError!void deleteEmptyFolder(str path)
```

Deletes a folder that has nothing in it.

### deleteFolder

```tempra declaration
FileError!void deleteFolder(str path)
```

Deletes a folder and everything in it, for good. A link to another place is deleted, but
not what it leads to. If something cannot be deleted, this stops there, and what is gone
by then stays gone.

### currentFolder

```tempra declaration
FileError!string currentFolder()
```

The folder that paths start from if they do not say otherwise.

## What is in a folder

### FolderEntry

```tempra declaration
struct FolderEntry
```

A file or folder in another folder.

- `string name`

  Without the path of the folder.

- `FileKind kind`

  Whether it is a file or a folder.

### entries

```tempra declaration
FileError!List<FolderEntry> entries(str path)
```

Reads what is in a folder, without what is in the folders there. It is sorted by name.

    for (entry in try files.entries("photos")) { ... }
