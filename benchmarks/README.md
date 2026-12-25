# Benchmarks

Each program is there twice: in Tempra, and in C or C++, written the way that people write each of them. Both do the same work and print the same.

```
python3 benchmarks/run.py build/tempra              All of them, with -O2
python3 benchmarks/run.py build/tempra -O3 trees    Only some, and with other options
```

`tempra` compiles both, so the same LLVM makes the code of both. If Clang and GCC are installed, they compile the ones in C and C++ as well.

The shortest of five runs with `-O2`, in milliseconds, in December 2026 on a server of GitHub with Linux on x64:

| | Tempra | C or C++, by `tempra` | Clang 18 | GCC 13 |
|---|--:|--:|--:|--:|
| `hashing` | 417 | 422 | 427 | 362 |
| `life` | 48 | 1441 | 1104 | 1500 |
| `mandelbrot` | 149 | 151 | 149 | 136 |
| `maps` | 213 | 404 | 420 | 427 |
| `matrices` | 64 | 66 | 67 | 122 |
| `nbody` | 300 | 300 | 300 | 286 |
| `pancakes` | 194 | 190 | 190 | 178 |
| `particles` | 124 | 121 | 287 | 178 |
| `primes` | 208 | 211 | 187 | 192 |
| `shapes` | 77 | 166 | 180 | 180 |
| `sorting` | 319 | 513 | 516 | 513 |
| `spectral` | 120 | 122 | 119 | 112 |
| `texts` | 443 | 472 | 476 | 478 |
| `trees` | 273 | 644 | 713 | 602 |
| `words` | 140 | 242 | 246 | 235 |

How long Tempra takes on average, if C and C++ take 1, on the servers of GitHub for each system:

| | All programs | Without `life` |
|---|--:|--:|
| Linux on x64 | 0.64 | 0.79 |
| Linux on ARM | 0.65 | 0.78 |
| Windows on x64 | 0.54 | 0.66 |
| Windows on ARM | 0.62 | 0.73 |
| macOS on ARM | 0.62 | 0.78 |

Differences of less than a tenth are chance. On ARM, `particles` takes up to 1.15 times as long as in C++, which is the most of all.

| Program | What takes the time |
|---|---|
| `hashing` | Calculating with integers |
| `life` | The Game of Life: reading eight neighbors in a field |
| `mandelbrot`, `nbody`, `spectral` | Calculating with real numbers |
| `maps` | Adding, finding and removing in a `Map` with numbers as keys |
| `matrices` | Three loops inside each other |
| `pancakes` | Turning around the start of short arrays |
| `particles` | A list of structs with real numbers |
| `primes` | A large array of `bool` |
| `shapes` | Calling methods of objects whose class is only known when the program runs |
| `sorting` | Sorting millions of numbers |
| `texts` | Writing and reading numbers, and putting texts together |
| `trees` | Millions of small objects on the heap |
| `words` | Counting words: a `Map` with texts as keys |

What the numbers do not say: where Tempra is a lot faster, that mostly comes from its library, which has a newer allocator, map and sorting than the usual libraries for C++. With the same ones, C++ would be as fast. In `life`, Tempra finds out by itself that the loop can work with vectors, and C++ would need a different loop for that. The other way around, Tempra looks at each index, which C++ does not do here.
