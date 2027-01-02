# 7. Find files that are there twice

The same photo is in `Pictures`, in `Pictures/backup`, and in `Downloads` with a `(1)` in its name. In this tutorial you write a program that finds all files with the same content, tells you how much space they waste, and can remove them. It has to read a lot, so it uses all processors of your computer.

**You learn:** going through folders, reading large files in pieces, checksums, threads, what the compiler does against data races, and asking before something is deleted.

**You need:** [the third tutorial](03-expenses.md) and [the fourth](04-read-a-server-log.md).

## A folder to practice

A program that deletes files should not learn on your real photos. Make the project and a few files:

```console
$ tempra new twins
Made 'twins'. Go there and use 'tempra run'.
$ cd twins
```

<!-- file twins/photos/sea.txt -->
```text
Imagine that this is a photo of the sea.
```

<!-- file twins/photos/backup/sea-copy.txt -->
```text
Imagine that this is a photo of the sea.
```

<!-- file twins/photos/hills.txt -->
```text
Imagine that this is a photo of a hill..
```

<!-- file twins/photos/notes.txt -->
```text
Print the one with the sea.
```

The first three have the same size, and only two of them are the same.

## Find all files

A folder has files and other folders, and those have files and folders again. That is a tree, and you know what helps with trees: a function that calls itself. Make `source/search.tempra`:

<!-- file twins/source/search.tempra -->
```tempra
import std.files;
import std.paths;

public struct FoundFile
{
    public string path;
    public uint64 size;
}

/// Adds all files in a folder, and in the folders in it.
public files.FileError!void findFiles(str folder, var List<FoundFile> found)
{
    for (entry in try files.entries(folder))
    {
        val path = paths.join(folder, entry.name);
        switch (entry.kind)
        {
            .Folder => try findFiles(path, var found),
            .File =>
            {
                val size = (try files.information(path)).size;
                found.add(FoundFile { path = path, size = size });
            }
            .Other => {} // Links, devices and the like.
        }
    }
}
```

`found` is a parameter with `var`, so all calls add to the same list. The caller owns it.

<!-- file twins/source/main.tempra -->
```tempra
import search;
import std.console;

!void main([]string arguments)
{
    val folder = if (arguments.length > 0) arguments[0].view() else ".";
    var found = List<search.FoundFile>();
    try search.findFiles(folder, var found);
    for (file in found)
    {
        console.printLine("{file.size:8}  {file.path}");
    }
}
```
```console
$ tempra run photos
      41  photos/backup/sea-copy.txt
      41  photos/hills.txt
      28  photos/notes.txt
      41  photos/sea.txt
```

## Which ones are the same?

We could compare each file with every other one. With 10,000 files, that would be 50 million comparisons. There are two better ideas, and we use both.

**Files of different size are different.** That costs nothing, because we have the sizes already. Most files in a folder are the only ones of their size, and we never have to read them.

**A checksum stands for the content.** SHA-256 turns any number of bytes into 32. Nobody has ever found two different files with the same result. So each file is read only once, and then we compare 32 bytes.

A video can be larger than the memory of the computer. So we do not read it as a whole, but in pieces:

<!-- add twins/source/search.tempra -->
```tempra
import std.checksums;

/// The checksum of what is in a file.
files.FileError![32]uint8 checksumOf(str path)
{
    var file = try files.open(path);
    var checksum = checksums.Sha256();
    var own []uint8 buffer = new [0; 1 << 16];
    while (true)
    {
        val length = try file.read(&var buffer[..]);
        if (length == 0)
        {
            return checksum.result();
        }
        checksum.add(buffer[..length]);
    }
}
```

- `files.open` gives a `File`. It closes itself when the function ends, also if that is because of a `try`.
- `new [0; 1 << 16]` makes 65,536 zeros in memory of their own. `own []uint8` says that we want them to be bytes, and that `buffer` owns them.
- `file.read` fills them with what comes next, and says how many there were. At the end of the file, that is 0.

Each file gets a place for its checksum. It is empty at first:

<!-- replace twins/source/search.tempra: public struct FoundFile -->
```tempra
public struct FoundFile
{
    public string path;
    public uint64 size;
    public ?[32]uint8 checksum = null; // Until somebody has read the file.
}
```

Now the search itself. It takes the files over, throws out those that cannot have a twin, reads the others, and puts those together that have the same checksum:

<!-- add twins/source/search.tempra -->
```tempra
/// Files with the same content.
public struct Group
{
    public uint64 size; // Of one of them.
    public List<string> paths = [];

    /// How much space there would be if only one of them was left.
    public uint64 waste => size * (paths.length - 1);
}

/// Finds the files that are there more than once. Those that waste the most come first.
public List<Group> findGroups(own List<FoundFile> found)
{
    var files = found;
    removeSingles(var files);
    readChecksums(var files);

    var groups = List<Group>();
    var places = Map<[32]uint8, usize>(); // Where the group with a checksum is in the list.
    for (file in files)
    {
        val checksum = file.checksum ?? continue;
        val place = *places.getOrAdd(checksum, groups.length);
        if (place == groups.length)
        {
            groups.add(Group { size = file.size });
        }
        groups[place].paths.add(file.path.clone());
    }
    groups.removeWhere((group) => group.paths.length == 1);
    groups.sortBy((a, b) => a.waste > b.waste);
    return groups;
}

/// Removes the files that are the only ones of their size, and those with nothing in them.
void removeSingles(var List<FoundFile> files)
{
    var counts = Map<uint64, int32>();
    for (file in files)
    {
        *counts.getOrAdd(file.size, 0) += 1;
    }
    files.removeWhere((file) => file.size == 0 || *(counts.get(file.size) ?? return true) == 1);
}

void readChecksums(var List<FoundFile> files)
{
    for (var file in files)
    {
        file.checksum = checksumOf(file.path) catch (_) null;
    }
}
```

Some files cannot be read, because they belong to somebody else or have just been deleted. For our purpose, that is no reason to stop. `catch (_) null` leaves the checksum empty, and `file.checksum ?? continue` skips the file later.

`main` shows the groups:

<!-- replace twins/source/main.tempra: !void main( -->
```tempra
!void main([]string arguments)
{
    val folder = if (arguments.length > 0) arguments[0].view() else ".";
    var found = List<search.FoundFile>();
    try search.findFiles(folder, var found);
    val count = found.length;

    val groups = search.findGroups(found);
    var uint64 waste = 0;
    for (group in groups)
    {
        waste += group.waste;
        console.printLine("{group.paths.length} times {group.size} bytes:");
        for (path in group.paths)
        {
            console.printLine("    {path}");
        }
    }
    console.printLine("{count} files, and {waste} bytes for nothing.");
}
```
```console
$ tempra run photos
2 times 41 bytes:
    photos/backup/sea-copy.txt
    photos/sea.txt
4 files, and 41 bytes for nothing.
```

Look at `val count = found.length;`. It stands in front of `findGroups(found)` because that call takes the list over. Put it behind, and the compiler tells you that `found` was moved.

## All processors at once

Now try it on a large folder. Most of the time goes into `readChecksums`, which does one file after the other, on one processor. Your computer has maybe eight of them, and seven do nothing.

The files have nothing to do with each other, so several can be read at the same time. A part of a program that runs beside others is called a *thread*. You do not need to start any yourself. `threads.changeEach` does the same as the loop, and spreads the items over all processors:

<!-- replace twins/source/search.tempra: void readChecksums( -->
```tempra
import std.threads;

void readChecksums(var List<FoundFile> files)
{
    threads.changeEach(var files, (file) =>
    {
        file.checksum = checksumOf(file.path) catch (_) null;
    });
}
```
```console
$ tempra run photos
2 times 41 bytes:
    photos/backup/sea-copy.txt
    photos/sea.txt
4 files, and 41 bytes for nothing.
```

That is the whole change. I tried both with `-O2` and a folder of 725 MB: it took 2.5 seconds before and 1.1 seconds now, on a computer with four processors. It is not four times as fast, because a few large files made up most of it, and each file is still read by a single thread.

### Count along

With a large folder, it would be good to see that something happens. So let us count the files that are done:

<!-- once replace twins/source/search.tempra: void readChecksums( -->
```tempra
void readChecksums(var List<FoundFile> files)
{
    var done = 0;
    threads.changeEach(var files, (file) =>
    {
        file.checksum = checksumOf(file.path) catch (_) null;
        done += 1;
    });
}
```
```console
$ tempra check
/home/ada/twins/source/search.tempra:96:9: warning: The value of 'done' is never read. [unused]
…
/home/ada/twins/source/search.tempra:97:35: error: Several threads run this function at once, but it changes 'done'. [thread-safety]
  97 |     threads.changeEach(var files, (file) =>
     |                                   ^^^^^^^^^
     = note: Two threads that change the same value at the same time would destroy it.
     = help: Declare 'done' as an 'Atomic' or a 'Locked', which several threads can change.
1 error and 1 warning. Run 'tempra explain thread-safety' to learn more.
```

What is wrong with `done += 1`? It is three steps: read the number, add 1, write it back. If two threads do that at the same moment, both read 5, and both write 6. One file is lost. It happens rarely, and only sometimes, and never when you look for it. Such a *data race* is one of the worst bugs that there are. Tempra does not compile a program that has one.

What you need is a number that does those three steps as one. That is an `Atomic`:

<!-- replace twins/source/search.tempra: void readChecksums( -->
```tempra
import std.atomics;
import std.console;

void readChecksums(var List<FoundFile> files)
{
    val done = atomics.Atomic<usize>(0);
    val count = files.length;
    threads.changeEach(var files, (file) =>
    {
        file.checksum = checksumOf(file.path) catch (_) null;
        val number = done.add(1) + 1;
        if (console.isShown() && number % 100 == 0)
        {
            console.print("\r{number} of {count} files");
        }
    });
    if (console.isShown())
    {
        console.clearLine();
    }
}
```

`done.add(1)` adds 1, and gives back what was there before. `done` is a `val`, although it changes: an `Atomic` is made for being changed by many, and needs no `var`.

`\r` goes back to the start of the line, so the next number replaces the last one. `console.isShown()` tells whether a person is looking. If the output goes into a file, nobody wants the progress in there.

For more than one number, there is `threads.Locked`. It holds any value, and lets one thread at a time use it. [Its page](../library/std.threads.md#locked) has examples.

## Remove them

The last part is the dangerous one, so three rules:

1. Nothing is deleted unless the user asks for it, with `--delete`.
2. The program asks for each group which file stays. No answer means that all of them stay.
3. It says what it does.

<!-- add twins/source/main.tempra -->
```tempra
/// Asks which file of a group should stay, and deletes the others.
!void cleanUp(search.Group group)
{
    for (i, path in group.paths)
    {
        console.printLine("  {i + 1}  {path}");
    }
    console.print("Which one stays? (Enter for all) ");
    val answer = console.readLine() ?? return;
    val number = answer.trim().parse<usize>() catch (_) 0;
    if (number == 0 || number > group.paths.length)
    {
        console.printLine("All of them stay.");
        return;
    }
    for (i, path in group.paths)
    {
        if (i + 1 != number)
        {
            try files.delete(path);
            console.printLine("Deleted {path}");
        }
    }
}
```

<!-- replace twins/source/main.tempra: !void main( -->
```tempra
import std.files;

!void main([]string arguments)
{
    var folder = ".";
    var isCleaning = false;
    for (argument in arguments)
    {
        if (argument == "--delete")
        {
            isCleaning = true;
        }
        else
        {
            folder = argument;
        }
    }

    var found = List<search.FoundFile>();
    try search.findFiles(folder, var found);
    val count = found.length;

    val groups = search.findGroups(found);
    var uint64 waste = 0;
    for (group in groups)
    {
        waste += group.waste;
        console.printLine("{group.paths.length} times {group.size} bytes:");
        if (isCleaning)
        {
            try cleanUp(group);
            continue;
        }
        for (path in group.paths)
        {
            console.printLine("    {path}");
        }
    }
    console.printLine("{count} files, and {waste} bytes for nothing.");
}
```

<!-- typed: 2 -->
```console
$ tempra run photos --delete
2 times 41 bytes:
  1  photos/backup/sea-copy.txt
  2  photos/sea.txt
Which one stays? (Enter for all) 2
Deleted photos/backup/sea-copy.txt
4 files, and 41 bytes for nothing.
```
```console
$ tempra run photos
3 files, and 0 bytes for nothing.
```

An answer such as `both` is no number, so `parse` fails, and `catch (_) 0` makes "keep all" of it. When something can be lost, a program should read every doubt as a no.

`folder` is a `str` here, a view of one of the arguments. It can be a `var`, and look at something else later. The arguments are there until `main` ends, so the compiler is content.

## What you know now

- **Think before you read.** Comparing sizes first saves more time than any number of processors.
- **Large files** are read in pieces, with one buffer that is used again and again.
- **`threads.changeEach`** and its sisters `forEach` and `forEachIndex` do independent work on all processors.
- **A data race does not compile.** `Atomic` is for single numbers, and `Locked` for everything else.
- **Ask before you delete,** and take no answer as a no.

The whole project is in [`finished/07-find-duplicates`](finished/07-find-duplicates/twins).

## Go on by yourself

1. Write `12.4 MB` and not `12400000`. You wrote a type like that [for money](03-expenses.md#adding-and-writing).
2. Many large files differ in their first bytes. Compare a checksum of the first 4 KB before you read all of a file. How much does it help with your files?
3. Skip folders such as `.git`, or let the user name some with `--skip`.
4. How does the program find out that `photos` does not exist, and what does it say? Make it a sentence.

**Next:** [8. Make a library](08-make-a-library.md), and let others use your work.
