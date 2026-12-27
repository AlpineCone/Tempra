# std.projects

What can stand in `project.tempra`. That file knows these names without an import, and has
a value `project`:

    Project project = Project
    {
        name = "stock",
        outputs = [Output { name = "stock" }, Output { name = "stockTool" }],
    };

It is ordinary Tempra that runs while compiling, so a function can make the value as well.
It can ask for `target.system`, and cannot do anything outside of its own files.

| Name | What it is |
|---|---|
| [`OutputKind`](#outputkind) | What a build makes. |
| [`Warnings`](#warnings) | What the compiler has to say besides errors. |
| [`Output`](#output) | A program or library that a project builds. |
| [`Part`](#part) | C, C++ and Objective-C files that are compiled in their own way. |
| [`Package`](#package) | Another project whose modules this one uses. |
| [`Project`](#project) | The file `project.tempra` has one value of this type, called `project`. |

### OutputKind

```tempra declaration
enum OutputKind
{
    Executable,
    StaticLibrary,
    SharedLibrary,
    Object,
}
```

What a build makes.

### Warnings

```tempra declaration
enum Warnings
```

What the compiler has to say besides errors.

- `None`

- `Usual`

  Imports and variables that nothing uses.

- `All`

  Also parameters that nothing uses, and functions, types and variables of a file that
  nobody else could use.

### Output

```tempra declaration
struct Output
```

A program or library that a project builds.

- `string name`

  The name of the file, without what each system adds to it.

- `OutputKind kind = .Executable`

  A program, unless this says something else.

- `string source = ""`

  The file that the program starts with. Without it, that is `main.tempra` for a
  program and a file with the name of the output for everything else. An output without any
  Tempra begins with a file in C or C++, such as `main.cpp`.

- `List<string> files = []`

  C, C++ and Objective-C files, object files and libraries that only this output needs.
  `c/*.c` means all of these files in a folder.

- `List<string> libraries = []`

  Names of libraries of the system that only this output needs, such as `m`.

- `List<string> frameworks = []`

  Frameworks of macOS that only this output needs, such as `Cocoa`. Other systems skip
  them.

- `bool hasConsole = true`

  Whether Windows opens a console for the program. Those with windows of their own do
  not need one.

- `string cpu = ""`

  The oldest processor that has to run this, as LLVM calls it, such as `x86-64-v3` for
  computers from about 2015 on. Newer ones calculate with larger vectors. `native` is the
  one of the machine that builds. Without this, everything runs.

- `string linkerScript = ""`

  Where everything goes in memory. Only for programs that need it.

### Part

```tempra declaration
struct Part
```

C, C++ and Objective-C files that are compiled in their own way. A library whose headers have
the same names as those of another one, or that needs other macros, can be a part.

- `List<string> files = []`

  The files, as in [`Project`](#project).

- `List<string> includeFolders = []`

  Folders with C headers that only these files see. They come before those of the project.

- `List<string> definitions = []`

  Macros that only these files get.

- `List<string> options = []`

  Options of Clang that say what the code means or which processor it is for. They begin with
  `-f`, `-m` or `-std=`, such as `-fno-strict-aliasing` or `-mavx2`.

### Package

```tempra declaration
struct Package
```

Another project whose modules this one uses. They are imported with this name in front:
`import json.parser;`, or `import json;` for the file `json.tempra`. `tempra add` writes
this, and `tempra update` changes it.

- `string name`

  The first word in imports from this package.

- `string path`

  Its folder. Nothing is downloaded during a build.

- `string address = ""`

  The Git repository that it was copied from.

- `string version = ""`

  The version there, which is a tag, a branch, or the number of a commit.

- `string folder = ""`

  Its folder in that repository, if that has more than the package.

- `string commit = ""`

  The commit that was copied. `tempra update --missing` gets exactly this one again.

- `string hash = ""`

  If this is given, the compiler makes sure that nobody changed the files.

- `string prebuilt = ""`

  If this is given, the C and C++ files of the package were compiled by its authors, and libraries are here in
  place of them. It is the number that Git has for the folder with the source files. `tempra update <name>
  --sources` gets those.

### Project

```tempra declaration
struct Project
```

The file `project.tempra` has one value of this type, called `project`. All paths start at
the folder of that file.

- `string name`

  The name of the program, unless `outputs` says something else.

- `string version = "0.1.0"`

  Any text that tells versions apart.

- `string sourceFolder = "source"`

  Where the Tempra files are.

- `List<Output> outputs = []`

  Without any, the project builds one program that has its name.

- `List<Package> packages = []`

  What this project uses. What those packages need themselves comes along, unless this
  list has another version of it.

- `List<string> targets = []`

  The systems to build for, such as `arm64-linux`. Without any, that is the one that the
  compiler runs on.

- `List<string> files = []`

  C, C++ and Objective-C files, object files and libraries that belong to the Tempra
  code. `c/*.c` means all of these files in a folder, `c/**/*.c` those in the folders in it
  as well, and `c/*` leaves out headers.
  Projects that use this one get them as well.

- `List<string> libraries = []`

  Names of libraries of the system, for this project and those that use it.

- `List<string> frameworks = []`

  Frameworks of macOS, for this project and those that use it. Other systems skip them.

- `List<string> includeFolders = []`

  Folders with C headers.

- `List<string> definitions = []`

  Macros for C, such as "NDEBUG" or "LIMIT=8".

- `string cppStandard = "c++23"`

  The version of C++ in which the files of the project are written, such as `c++20`. Packages
  have their own.

- `string cStandard = ""`

  The version of C, such as `c11`. Without it, that is the newest one that has everything of `c17`
  and what GCC and Clang add to it.

- `List<Part> parts = []`

  More files in C, C++ and Objective-C, with settings of their own.

- `bool loadsLibraries = false`

  Whether the code loads libraries of the system while it runs, as SDL does for windows
  and sound. Programs for Linux then use the C library of the system where they run. They
  can still be built on every system.

- `Warnings warnings = .Usual`

  What the compiler reports about the files of the project. Those of packages are the
  business of their authors.
