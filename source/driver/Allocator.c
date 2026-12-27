// The allocator that programs get, for the compiler itself. See `Memory.cpp`.
#ifndef __clang__
// The names that GCC has for the same.
#define __c11_atomic_load __atomic_load_n
#define __c11_atomic_store __atomic_store_n
#define __c11_atomic_exchange __atomic_exchange_n
#define __c11_atomic_compare_exchange_weak(place, expected, wanted, good, bad)                                                             \
    __atomic_compare_exchange_n(place, expected, wanted, 1, good, bad)
#endif
#include "../../runtime/allocator.c"
