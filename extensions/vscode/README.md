# Tempra for Visual Studio Code

This extension connects the compiler of [Tempra](https://github.com/AlpineCone/Tempra) with Visual Studio Code. The compiler contains the language server, so both always agree.

- Completion with documentation, also for headers of C and C++
- Errors and warnings while you type, with fixes that the compiler has tried
- Renaming, references, callers, definitions, outlines and hints about types
- Formatting
- Buttons to run and to debug a file or a project, and tasks for `build`, `run` and `test`

## Start

1. Get the compiler from the [releases](https://github.com/AlpineCone/Tempra/releases/latest) and put it into a folder in `PATH`, or set its path in the setting `tempra.compiler`.
2. Open a `.tempra` file, or a folder with a `project.tempra`. `tempra new <folder>` makes one.

Debugging needs GDB 14 or newer, or `lldb-dap`, which comes with LLVM and Xcode.

A file `.vscode/launch.json` is only necessary for more than the button does:

```json
{
    "configurations": [
        { "type": "tempra", "request": "launch", "name": "Shop", "output": "shop", "args": ["--test"], "env": { "LEVEL": "3" } }
    ]
}
```

## Build it yourself

`npm install` and `npm run package` make `tempra.vsix`. `code --install-extension tempra.vsix` installs it.
