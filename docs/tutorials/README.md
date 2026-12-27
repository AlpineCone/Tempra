<p><a href="../../README.md"><picture><source media="(prefers-color-scheme: dark)" srcset="../logo/logo-dark.svg"><img src="../logo/logo.svg" alt="Tempra" height="40"></picture></a></p>

# Tutorials

These ten tutorials take you from your first program to a game with a window. In each of them you build one thing that is useful in real life, step by step, and at the end you have a program that is yours to change.

They build on each other. If you have never written a program, start with the first one and take your time. If you know another language, look at what each one teaches, and start where it gets interesting.

| | What you build | What you learn |
|---|---|---|
| 1 | [Split a bill](01-split-a-bill.md) | Values, text, questions to the user, loops, functions |
| 2 | [Learn with flash cards](02-flash-cards.md) | Lists, structs, reading files, passing errors on |
| 3 | [Keep track of your money](03-expenses.md) | Projects and modules, methods, tests, enums, maps, JSON |
| 4 | [Read a server log](04-read-a-server-log.md) | Who owns a value and who borrows it, interfaces, measuring |
| 5 | [Make a website from text files](05-make-a-website.md) | Data as enums, recursion, writing to anything, documentation |
| 6 | [Calculate a spreadsheet](06-spreadsheet.md) | Trees, `own` pointers, a parser |
| 7 | [Find files that are there twice](07-find-duplicates.md) | Folders, large files, threads |
| 8 | [Make a library](08-make-a-library.md) | Generic code, code that runs while compiling, packages |
| 9 | [A preview in the browser](09-preview-in-the-browser.md) | Programs for the web, JavaScript, `unsafe` |
| 10 | [Write a game](10-write-a-game.md) | A library in C, classes, time |

After the third one, you can write small tools for yourself. After the sixth, you know the ideas that make Tempra special. The rest shows how far they go.

## Before you start

1. Get the [newest release](https://github.com/AlpineCone/Tempra/releases/latest) for your system, and unpack it. It has the compiler `tempra`, which needs nothing else, and an editor.
2. Put its folder into your `PATH`, so that you can write `tempra` in every folder. On macOS, `xattr -dr com.apple.quarantine <folder>` allows the programs to run. On Windows, choose *More info* and *Run anyway*.
3. Open a terminal and write `tempra version`. If it answers with a version, you are ready.

You can write your programs in any editor. The one that comes with Tempra, and [the extension for Visual Studio Code](../../extensions/vscode), complete names and show mistakes while you type, which helps a lot when everything is new.

## How to read them

- **Type the programs** rather than copying them. It is slower, and that is the point: your fingers learn too, and you will make the mistakes that teach you something.
- **Run the program after each step.** A line with a `$` in front is a command for the terminal. You type it without the `$`. Below it is what you should see, and `…` stands for something that is different each time.
- **A block of code** that belongs to a file replaces what has the same name there, or is added at the end, as the text says. If it begins with `import`, that line goes to the others at the top of the file.
- **If you are stuck,** compare with the finished program. The end of each tutorial has a link to it.
- **Do one of the exercises** before you go on. They are small, and what you find out by yourself stays.

Each step here is run by a program whenever Tempra changes, just as you would do it. If something does not work for you, it is probably a typing mistake, and the message of the compiler says where.

## Next to the tutorials

- [Learn Tempra](../guide.md) explains the language chapter by chapter, and shows what is different from C++. Read it when you want to know more about something that a tutorial has only used.
- [Errors explained](../errors.md) helps when the compiler refuses something: each kind of error, with an example and how to do it right.
- The [reference](../reference.md) has every rule in one place.
- The [standard library](../library/README.md) lists all types and functions.
