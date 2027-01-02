<p><a href="../README.md"><picture><source media="(prefers-color-scheme: dark)" srcset="logo/logo-dark.svg"><img src="logo/logo.svg" alt="Tempra" height="40"></picture></a></p>

# What is new

## Next version

Shorter ways to write what programs do all the time. Everything that compiled before means the same as before.

**Language**

- [Functions of one line](reference.md#functions): `int32 twice(int32 n) => n * 2;`.
- [Check and name in one step](reference.md#optionals): `if (val user = find(id)) { ... }` and `while (val line = lines.next()) { ... }`. What the condition makes only to find the value ends before any block begins, so a lock is free again, also in the `else`.
- [Ranges as a test](reference.md#ranges-as-a-test): `c in 'a'..='z'`. Each value is computed once.
- [Unpack or leave](reference.md#is): `val .Circle(r) = shape else return;`.
- [Conditions of cases](reference.md#conditions-of-cases), `.Box(w, h) if (w == h) => ...`, and [patterns in patterns](reference.md#patterns-in-patterns), `.Group(.Circle(r))`. A condition can only look at the value, and with `switch (own x)`, the data moves only after it was true.
- [The other fields from another value](reference.md#structs): `Style { width = 20, ..old }`.
- `"{count=}"` writes `count = 3`, for [a quick look](reference.md#text).
- [Names for the data of an enum](reference.md#enums): `.Box(width = 3, height = 4)`.
- [The fields of each item in a loop](reference.md#for): `for ((x, y) in points)`.
- [Some names of a module](reference.md#modules-and-projects), which then stand alone: `import std.threads { Locked };`.
- [Defaults for type arguments](reference.md#generic-code): `struct Ring<T, usize size = 16>`.
- [`clone()`](reference.md#copies-on-request) for structs and enums that declare `Cloneable`, and [a text](reference.md#structs-as-text) for enums with data that declare `Formattable`. Types with a destructor, a `*var` or a raw pointer get no `clone()` by themselves.

**Systems and numbers**

- [Programs for systems with 32 bits](reference.md#systems-with-32-bits): `x86` and `arm32` for Linux and Android, `x86` for Windows, and both without a system, also for microcontrollers. C and C++ in a program work there as well.
- `float128` works on all systems. It was only there on Linux.
- Numbers of all sizes can be written and read as text. `float65` to `float128` and whole numbers with more than 128 bits could not.
- `std.math` calculates with all digits of a `float128`. It had those of a `float64` before, and larger numbers became infinite.
- `tryCast`, `maxValue` and `minValue` work for whole numbers with more than 128 bits, and everything works for `int1`.
- A function for C with a number that C does not have, such as a `float24`, is an error.
- Assembly knows the registers of processors with 32 bits.
- A function with `@naked` may choose its assembly with `comptime if`. It was empty then, without an error.

**Memory safety**

Each of these could use memory that was gone, or crash, without `unsafe` in the program:

- `defer` with a call that uses a value made in the same line keeps that value until the block ends.
- A `virtual` method in a class that is not `open` crashed the program when it was called.
- A pointer to the data of an enum in a `packed struct` is refused now, as one to its fields has been. The address may not fit the type.

**Errors**

- Every message of the compiler, with its notes, its help and the texts in the code, is a full sentence with a capital letter and a period. Long ones are split, and many say the same in simpler words. This also goes for the messages of `tempra` itself and of programs that stop.
- A program that reads the output of the compiler may have to follow: the texts after `error: ` have changed, and the places and words in front of them have not. `built ...` is as before.

**Library**

- `List`, `Map` and `Set` have `clone()`, as `string` does.

**Editor**

- *Run > Build options…*, also at the end of the list next to Run, builds for another system or processor, strips the program, adds debug information, links it static or not, checks for overflow, and takes any other option of `tempra build`. Each project has its own. CMake and makefile projects get their variables there.
- Debug always builds with debug information, also in the fast ways to build, so that breakpoints work there. Those in `main` were skipped before in every program that was built with `-O1` or more and `-g`.
- Programs for the web run in Node.
- *Build options…* offers `x86` and `arm32` too.
- Suggestions, renaming, and what the mouse shows work for all of this, and also for the names of the data of an enum.

## 0.1.3

The compiler finds mistakes with memory that it missed before. Some programs that compiled have to be changed a little, and the errors say how. `tempra upgrade` gets this version.

**Memory safety**

Each of these could use memory that was gone, or let two threads change one value, without `unsafe` in the program:

- A `*var T`, a `[]var T` or a short function that is reached through a pointer that can only read can only be read as well. A method that gives such a pointer to others or changes something through it ends with `var`.
- A pointer that is stored through several others, by a method, a destructor or a short function, is noted in every place where it may be.
- After a comparison with `null`, the compiler notices everything that can make the value null again: a short function, `defer`, the right side of `&&` and `||`, and later arguments of the same call.
- Enums and structs that contain each other always count as borrowing if one of them does.
- An object can no longer be made to point into itself, and then move.
- An object of C++ that keeps the address of what it gets by reference needs `unsafe`, as far as its class shows that. So do variables of C++ that can change.
- An object of a class of C++ with a pointer in it no longer goes to other threads, unless a struct around it says `unsafe Sendable`.
- In optimized programs, loops with a counter of 128 bits check their indexes also when they run for more than 2^64 rounds.

**Compiler**

- `"{maybe()}"` works for functions whose result can be null and owns memory, such as `?string`.

**Editor**

- Going to a declaration from the declaration itself no longer adds a step to *Back* that leads nowhere.

## 0.1.2

C and C++ in the editor with the same help as Tempra, projects with CMake and makefiles, a terminal, packages that are compiled already, and values without the name of their type. `tempra upgrade` gets this version.

**Language**

- `.{ x = 1 }` and `.(1)` make a value of the type that is wanted, without its name: `List<Point> path = [.{ x = 1 }, .{ x = 5 }];`. `new .(1)` does the same for a pointer. The name can still be written.

**Packages**

- `tempra add sdl` gets a library that is compiled already, and the first build no longer takes minutes. All packages in [TempraPackages](https://github.com/AlpineCone/TempraPackages) have [compiled libraries](reference.md#compiled-libraries) for Linux, Windows, macOS, Android and the web. `--sources` gets the source files, as before.
- `tempra update sdl --prebuilt` changes a project that has the source files, and `--sources` changes back.
- `tempra pack` compiles a package for others, for one target after the other.

**Compiler**

- clangd is a part of the compiler. `tempra clangd` runs it, for every editor that wants to help with C and C++.
- `tempra new --cpp` and `tempra new --c` make projects without any Tempra in them. They are built, run and debugged like the others, for every system, and need no other compiler and no CMake.
- `cppStandard = "c++20"` and `cStandard = "c11"` in `project.tempra` choose the version of C++ and C, and `-std=c++20` does on the command line. Packages keep their own.
- `files = ["source/**/*.cpp"]` takes the files in all folders inside of `source`, and an output can start with `main.cpp` or `main.c` without saying so.
- `tempra compile-commands` writes `build/compile_commands.json`, which tells clangd and other tools how the C and C++ files of a project are compiled.
- Numbers of unusual sizes, such as `float33`, can be written as text and turn into wider types. The compiler stopped with a message about invalid code before.
- `bfloat16` works in programs for every system, where calculating with it did not link before. The same goes for a `cast` from `int128` to `float16`.
- A variable with a value like `call() catch (error) { ... }` is no longer called unused when the statement right after it is the only one with it.

**Library**

- `float24`, `bfloat16` and other unusual sizes are written with only as many digits as they need, such as `0.333334`, and `parse` rounds to them once and says when a number is too large.
- Programs that several threads start at the same time no longer get the pipes of each other. Reading what one of them wrote could take until the others had ended.

**Editor**

- C and C++ get the same help as Tempra: suggestions, explanations, parameters, problems and what mends them, colors by meaning, hints, going to declarations, all uses, callers, and renaming. Projects of Tempra need no settings for that. Files without a project get it too, with the headers that the compiler brings along.
- *File > Packages…* fits into every window. What the project uses and what can be added are in one list that scrolls, and the field above it searches both.
- `Delete` moves the chosen file or folder in the list on the left to the trash, after a question that Enter confirms. `Shift+Delete` deletes it for good, and `F2` renames it. The arrow keys go through the list, open and close folders, and Enter opens a file. All of this also works in the window that opens a folder. Letters typed after a click on a file still go to the code.
- The arrow keys and Enter work in every menu, and Left and Right go to the next one.
- Tabs that do not fit scroll with the wheel and with two arrows, and the chosen one is always visible. The projects on the start page scroll too, and the bar of the suggestions can be dragged.
- The mouse selects text in *Output*: a double click takes a word, a third one the line, and `Shift` with a click makes it longer. `Ctrl+C` or the right mouse button copies it, and `Ctrl+A` selects everything. If you have scrolled up or are selecting something, new lines no longer move the text away.
- Buttons are as wide as their text in every size and font. In some sizes, those of the lower part ended in `…`, as in `Out…`.
- In a small window, the buttons at the top, the bar that finds text, the search in all files and the settings take less room, so that nothing is cut off.
- Projects with CMake and with makefiles can be opened, built, run, tested and debugged, with the same buttons as those in Tempra. clangd learns from them how the files are compiled.
- *New project…* also makes programs and libraries in C++ and C.
- A terminal: *View > Terminal*, or `` Ctrl+` ``, opens a shell in the folder of the project. Programs with colors and those that need the whole screen work in it, and a click with `Ctrl` on a path in it opens the file.
- Tempra has a logo. It is on the start page, on the icon of the window and next to files in Tempra.

**Extension for Visual Studio Code**

- It has the logo as its icon and next to files in Tempra.

**Known limits**

- Projects with makefiles were not tested on Windows. They need Make to be installed there.
- In CMake projects that use MinGW on Windows, the help with C++ was only tested with a MinGW compiler on Linux.
- Programs for macOS that calculate with `float33` to `float63` while they run do not link yet.

## 0.1.1

Clearer error messages, shorter syntax, ten tutorials, and faster threads, texts and builds. `tempra upgrade` gets this version.

**Packages**

- [TempraPackages](https://github.com/AlpineCone/TempraPackages) has five more libraries around SDL, for pictures, sound, fonts, networks and shaders: `sdlImage`, `sdlMixer`, `sdlTtf`, `sdlNet` and `sdlShadercross`. They need this version of the compiler.

**Documentation**

- Ten [tutorials](tutorials/README.md) for beginners, each of which builds a real program: from splitting a bill to a website, a spreadsheet, a library and a game. Their steps are run whenever Tempra changes.
- The [reference](reference.md) explains much more, with almost twice as many examples, and has a list of what the compiler says and what helps.

**Language**

- `public { ... }` and `internal { ... }` count for everything between the braces, so the word does not have to be in front of each declaration.
- `if (shape is .Circle(radius))` asks for one value of an enum and names its data, without a whole `switch`.
- `Point { x, y }` takes the variables `x` and `y` for the fields with these names.
- `val (x, y) = point;` takes a struct apart.
- Arguments can have names, as in `openWindow("Bricks", isFullScreen = true)`. This also leaves out defaults in the middle.
- `["Ada": 36, "Bob": 41]` is a map.
- A struct with `: Formattable` and no method `format` is written with its fields, such as `Point { x = 1, y = 2 }`.

**Errors**

- All messages of the compiler are new, about 700. They say what is wrong in plain words, show the code with the names from your program, and nearly always say what to write instead.
- Other places that have to do with an error are shown with it: where a value was moved, who still borrows it, where a name is declared. A `note` tells the rule behind it.
- `tempra explain moved-value` explains a kind of error, with an example and how to do it right. Each error has the name of its kind in brackets, and [errors explained](errors.md) has all 59 of them on one page.
- A name with a mistake in it gets the one that was meant: `did you mean 'length'?`. This also works for modules, options and commands.
- Habits from C, C++, C#, Java, Python, Rust and JavaScript are recognized, such as `const`, `->`, `foreach`, `nullptr`, `println`, `&&` written as `and`, or `int x[3]`, and the message says what Tempra has for them.
- Errors in the code of the library that come from how it is used are shown where your program uses it.
- A mistake deep in brackets, such as a missing `,`, gives one error, and no longer others about the code behind it.
- In a terminal, messages have colors, and the last line counts them.
- An index that is out of range is named when a program without optimization stops: `the index is out of range (index 5, length 3)`.

**Compiler**

- An enum that leads to values of its own type, such as a tree with `own *Expression`, no longer crashes the compiler.
- The library of C++ comes along for Linux, Windows, Android and the web, with exceptions and everything else. Programs with C++ in them need no other compiler any more, and can be built for all of these from every system.
- `setjmp` and `longjmp` of C work on the web.
- A `size_t *` in a header of C is a `?raw *var usize`. Before, it was one of `uint64`, so that the address of a `usize` did not fit.
- Files in C and C++ that only name `__DATE__` or `__TIME__`, such as a comment does, are no longer compiled again each time.
- Large projects in C and C++ take much less memory to compile. With 1,000 files of C++, it was 14 GB, and is 1.4 GB now.
- `parts` in a project file are C and C++ files with include folders, macros and options of their own, so that libraries whose headers have the same names can be in one program.
- Functions for C can take pointers to types whose fields C hides, such as `SDL_AudioStream` in the callback that fills a sound.
- Every file is named when it is compiled, in Tempra as well as in C and C++, with how many there are, such as `[3/57] source/shapes.c`. `--no-progress` turns that off. Files that have not changed since the last time are not compiled again, and not named.
- Programs that use `random.Random()` can be built for Windows.
- The compiler uses the allocator of Tempra for itself. Looking for errors in the editor takes about a sixth less time, and building it again after a change a tenth.
- `target.isProgram` tells whether a program is made, and not a library or an object file.

**Library**

- `threads.forEach`, `changeEach` and `forEachIndex` keep their threads for the next call, and hand out short work many items at once. A call for a few short items took about 110 microseconds on a computer with 4 processors, and takes 10 now. Items must not wait for each other.
- `find`, `contains`, `lines`, `split` and `isUtf8` look at 32 letters at once. Where nothing is found for a while, they are 2 to 10 times as fast.

**Editor**

- On Linux, the editor runs directly on Wayland if the desktop has it, so letters are sharp when the screen is scaled. X11 still works, and `SDL_VIDEO_DRIVER=x11` chooses it.
- A window that was larger than the screen the last time is made to fit.
- During a build, *Output* lists the files as they are compiled, and the line at the bottom counts them.
- The scroll bar for long lines has a strip of its own at the bottom, and is easier to see. It is also there when tabs or the types that the editor shows make a line too long.
- A click to the right of a folded part puts the caret behind its closing brace. Enter starts a line below it, and the part stays folded.
- `override`, taken with Enter or followed by a space, lists the methods of the base classes that can still be overridden, those that have to be first. The chosen one is written whole, with the caret in its body, and what its types need is imported.
- Between the `<>` that the editor completes, as in `var a = List<>`, only types are suggested, and no longer values first.
- `cast`, `truncate` and `bitCast` written next to a value take it into their parentheses, together with the type that is wanted there: `int32 a = cast count;` becomes `int32 a = cast<int32>(count);`.
- Many more problems have a button that fixes them, about 50 kinds: names with a mistake in them, `val` that has to be `var`, values that need a cast or can be null, missing methods of a base class or an interface, functions that do not exist yet, and signs from other languages such as `++` and `? :`. The compiler checks each fix before it is shown, so that only those that work are there.
- The explanation of a problem has what helps and the rule behind it on lines of their own.
- Each problem in *Problems* has a button that goes there and shows its fixes.

**Extension for Visual Studio Code**

- It has the same methods to override, casts and fixes.
- Each problem links to the page that explains it, and shows the other places that have to do with it.

## 0.1

The first release: the compiler with everything inside, the standard library, the editor, the extension for Visual Studio Code, and the documentation.

New since the last builds, for those who used them:

**Compiler**

- After a change, `tempra build` and `tempra run` only compile what depends on it, on all processors. Without a change, there is nothing to build.
- `tempra version` says which one this is. `tempra upgrade` gets the newest one, and `tempra upgrade --check` only looks for it.
- Warnings for variables, imports and values that nothing uses. `--warnings none`, `usual` or `all`, and `--warnings-as-errors`, or `warnings` in the project.
- `tempra outputs` lists the kinds of files that it can make.
- An unknown command gets a short answer with the most similar one.

**Language**

- Loops with steps, and backwards: `for (i in 0..10 by 2 reversed)`.
- `_` stands for a value, a parameter or a variable that has to be there but is not needed.

**Library**

- `Locked.get` and `getWhen` give back a value.
- `parse` reads `0x1f`, `0b101`, `0o17` and `1_000`.
- Dates can be written and read in any form.
- Checksums, Base64, colors in the console, and moving its cursor.

**Speed**

- Memory comes from an allocator of its own on all systems, and not only on Linux.
- More loops calculate with vectors, such as those that look at the neighbors of an element.

**Packages**

- A project keeps the exact commit of each package, and `tempra update --missing` gets those that are not there yet.

**Editor**

- The files at the side, the panel at the bottom and the parts of the debugger can be folded.
- If another program changes a file, the editor takes over the changes, puts them together with yours, or asks. Text that was not saved comes back after a crash.
- Arguments, folder and variables for Run and Debug.
- Search for whole words, keys of your own, a list of who calls a function, and pages for pictures and Markdown.

**Visual Studio Code**

- An extension with colors, completion, warnings, documentation, renaming, Run and Debug. It is the file `tempra.vsix` of the release, for the command *Install from VSIX*.
