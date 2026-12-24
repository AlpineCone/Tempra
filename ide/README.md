# The Tempra editor

An editor for Tempra, written in Tempra. Windows, input and drawing go through [SDL](https://github.com/AlpineCone/TempraPackages/tree/main/sdl), which `tempra` compiles together with the editor. Letters, icons and shapes are drawn by the editor itself, and everything that it knows about code comes from `tempra language-server`.

```
cd ide
tempra vendor https://github.com/AlpineCone/TempraPackages main sdl
tempra build -O2
build/O2/tempraEditor <folder or file>
```

It uses the `tempra` that stands beside it, or the one that `TEMPRA` names, or the one in `PATH`.

`Ctrl+Shift+P` lists all commands with their keys. On a Mac, the command key takes the place of `Ctrl`. Some of them:

| Keys | |
|---|---|
| `Ctrl+P`, `Ctrl+T`, `Ctrl+Shift+O` | Go to a file, a name in the project, a name in this file |
| `Ctrl+Space` | Suggestions |
| `F12`, `Alt+Left`, `Shift+F12` | Definition, back, all uses |
| `F2` | Another name, in all files |
| `Ctrl+.` | Fixes for a mistake |
| `Ctrl+D` | One more caret at the next place with the same word |
| `Ctrl+F`, `Ctrl+Shift+F` | Find in this file, in all files |
| `Ctrl+Shift+B`, `F5`, `F6` | Build, run, test |
| `F9`, `Ctrl+F5` | Set a breakpoint, debug |
| `F5`, `F10`, `F11`, `Shift+F11` | While debugging: go on, step over, into and out |

Files are put in order when they are saved.

Debugging needs GDB 14 or newer, or LLDB with `lldb-dap`, which comes with Xcode and with LLVM. A click next to the number of a line sets a breakpoint too.

## Tests

`tempra test` runs the tests of the parts. `tests/editor.sh <compiler> <editor>` starts the editor and uses it as a person would, with the steps in [tests/editor.txt](tests/editor.txt), or with `debugging` as the third argument, those in [tests/debugging.txt](tests/debugging.txt).
