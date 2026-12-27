# The Tempra editor

An editor for Tempra, written in Tempra. Windows, input and drawing go through [SDL](https://github.com/AlpineCone/TempraPackages/tree/main/sdl), which `tempra` compiles together with the editor. Letters, icons and shapes are drawn by the editor itself, and everything that it knows about code comes from `tempra language-server`, and for C and C++ from `tempra clangd`.

```
cd ide
tempra update
tempra build -O2
build/O2/tempraEditor <folder or file>
```

It finds the compiler by itself if that is in the folder of this repository, in `build` for example, or next to the editor, or in `PATH`. `TEMPRA` can name another one. If there is none, the editor asks where it is and remembers that; *Help > Choose the compiler…* changes it.

On Linux it runs on Wayland and on X11, and takes Wayland if the desktop has it. `SDL_VIDEO_DRIVER=x11` in the environment chooses X11 anyway. On GNOME, the title bar comes from libdecor (`libdecor-0-0` and `libdecor-0-plugin-1-gtk` on Ubuntu, usually there already). Without that library, the editor uses X11 there.

## What it does

Everything is in the menus, on buttons, and in the menus of the right mouse button. Keys are only a shorter way: each menu shows the one for its commands. On a Mac, the command key takes the place of `Ctrl`.

- **Projects**: the start page makes a new program or library, opens a folder, and lists what you had open. Several projects can be open next to each other, and *File > Packages…* adds, updates and removes what a project uses: packages by name, Git repositories, and the other open projects. The field at the top searches in all of them. What was open the last time is there again: files, places, breakpoints and watched values.
- **Files**: new, rename, delete to the trash, copy the path, and show in the file manager, all with the right mouse button in the list on the left. After a click there, `Delete` moves a file to the trash, `Shift+Delete` deletes it for good, `F2` renames it, and the arrow keys and Enter go through the list. Letters go on to the code.
- **Writing**: suggestions with explanations next to them, parameters of a call, problems with their fixes while you type, inferred types, several carets, folding (a click to the right of a folded part goes behind its closing brace, so that Enter starts a line below it), moving and copying of lines. A few letters of a name are enough, such as `i3` for `int32`. `override` lists the methods that can be overridden and writes the chosen one with everything it needs, and `cast` next to a value takes it into the parentheses. Enter behind `void draw()`, `if (isOpen)` or `for (each in list)` adds the braces and goes between them. *Edit* and *Code* also have commands to finish a line, to start a new one above or below, and to select more. Pasted lines get the indentation of their new place. Files are put in order when they are saved.
- **C and C++**: they get the same help as Tempra, and *New project…* makes programs and libraries in them, which Run, Debug and the ways to build treat like the others. For the files of a project, `project.tempra` says how they are compiled, and nothing has to be set up. Other folders can have a `compile_commands.json`, which CMake and others write, and a single file is read as the compiler would compile it, with the headers that it brings along. A dot after a pointer becomes an arrow with the suggestion, and an include that is missing comes with it. Files are put in order when they are saved only if there is a `.clang-format`.
- **Saving**: when another program has changed a file, its changes and yours come together if they are in different lines. If they are in the same ones, the editor asks which to keep. Text that nobody has saved yet comes back if the editor or the computer stops.
- **Reading**: rest the mouse on a name to see what it is. Names in explanations, in suggestions and in comments lead further with a click. What mends a problem is a button above its explanation, and the light bulb in *Problems* shows the same. Only what the compiler has tried is offered. Go to the declaration, find all uses, list the functions that call it, rename everywhere, and find or replace in all files, also only whole words. Markdown files can be shown as pages, and PNG and BMP files as pictures. The field at the top finds files and names.
- **Running**: Run, Debug and Run all tests are at the top right, next to how the program is built. What a program writes appears below, where you can also type something for it. The mouse selects text there, and `Ctrl+C` copies it. A small arrow next to `main` and next to each test starts just that. *Run > Arguments and folder…* also sets environment variables.
- **Terminal**: *View > Terminal*, or `` Ctrl+` ``, opens your shell at the bottom, in the folder of the project and with `tempra` among its programs. The same key leads back to the code. It runs everything that other terminals do, such as Git, `vim` or `ssh`, with colors. Copy and paste are `Ctrl+Shift+C` and `Ctrl+Shift+V`, because programs need the ones without `Shift`; `Ctrl+C` copies too while something is selected. `Ctrl` and a click on a path such as `source/main.tempra:3:5` open the file there. On Windows the shell is PowerShell, and elsewhere the one that `SHELL` names.
- **Debugging**: a click next to the number of a line sets a breakpoint. The right mouse button there gives it a condition, or a message to write instead of stopping. The page of the debugger shows the functions that are running, the variables, which can be changed, and values that you watch. This needs GDB 14 or newer, or LLDB with `lldb-dap`, which comes with Xcode and with LLVM.
- **Settings**: five palettes whose colors can all be changed, fonts, the size of the code and of all other text, what happens while you write, and the keys of every command.
- **Room for the code**: the files, the part at the bottom and the columns of the debugger can be folded with the small arrows in their corners, which leaves an edge that brings them back. `Ctrl+Shift+B` does that with everything but the code.

## Tests

`tempra test` runs the tests of the parts. `tests/editor.sh <compiler> <editor>` starts the editor and uses it as a person would, with the steps in [tests/editor.txt](tests/editor.txt). With `projects`, `debugging`, `saving`, `looking`, `helping`, `cpp`, `lists` or `terminal` as the third argument, it follows the file with that name. On Linux it uses the desktop that it is started from, or a hidden X11 screen (`xvfb-run`) if there is none.
