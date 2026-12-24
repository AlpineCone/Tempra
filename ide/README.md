# The Tempra editor

An editor for Tempra, written in Tempra. Windows, input and drawing go through [SDL](https://github.com/AlpineJoyrider/TempraPackages/tree/main/sdl), which `tempra` compiles together with the editor. Letters, icons and shapes are drawn by the editor itself, and everything that it knows about code comes from `tempra language-server`.

```
cd ide
tempra vendor https://github.com/AlpineJoyrider/TempraPackages main sdl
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

Files are put in order when they are saved.

## Tests

`tempra test` runs the tests of the parts. `tests/editor.sh <compiler> <editor>` starts the editor and uses it as a person would, with the steps in [tests/editor.txt](tests/editor.txt).
