# Benchmarks

Each program is there twice: in Tempra, and in C or C++, written the way that people write each of them. Both do the same work and print the same.

```
python3 benchmarks/run.py build/tempra              All of them, with -O2
python3 benchmarks/run.py build/tempra -O3 trees    Only some, and with other options
```

`tempra` compiles both, so the same LLVM makes the code of both. If Clang and GCC are installed, they compile the ones in C and C++ as well.

The shortest of five runs with `-O2`, in milliseconds, in December 2026 on a virtual machine with Linux:

| | Tempra | C or C++, by `tempra` | Clang 18 | GCC 13 |
|---|--:|--:|--:|--:|
| `hashing` | 433 | 428 | 434 | 435 |
| `life` | 1470 | 1570 | 1300 | 1635 |
| `mandelbrot` | 145 | 148 | 149 | 149 |
| `maps` | 233 | 299 | 309 | 332 |
| `matrices` | 109 | 141 | 113 | 172 |
| `nbody` | 270 | 277 | 273 | 264 |
| `pancakes` | 226 | 218 | 221 | 214 |
| `particles` | 153 | 152 | 284 | 205 |
| `primes` | 286 | 295 | 271 | 274 |
| `shapes` | 100 | 165 | 134 | 149 |
| `sorting` | 484 | 641 | 637 | 738 |
| `spectral` | 115 | 113 | 118 | 116 |
| `texts` | 453 | 520 | 574 | 506 |
| `trees` | 353 | 835 | 849 | 752 |
| `words` | 188 | 297 | 316 | 323 |

Tempra takes 0.83 times as long as C and C++ on average. Differences of less than a tenth are chance.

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

What the numbers do not say: where Tempra is a lot faster, that mostly comes from its library, which has a newer allocator, map and sorting than the usual libraries for C++. With the same ones, C++ would be as fast. The other way around, Tempra looks at each index, which C++ does not do here.
