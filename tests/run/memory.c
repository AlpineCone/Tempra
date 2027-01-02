// Blocks of many sizes, whose bytes nobody else may change, also between threads. And the
// functions that copy, fill and compare bytes, at all small lengths and places.
// not on the web: programs there have one thread
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

enum { SlotCount = 4000, Rounds = 150000, SharedCount = 500 };

typedef struct Item {
    unsigned char *start;
    size_t size;
    unsigned char mark;
} Item;

static unsigned next(unsigned *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void stop(const char *what) {
    printf("wrong: %s\n", what);
    exit(1);
}

/// Only some bytes of large blocks, or this takes long.
static void fill(Item *item, size_t from) {
    const size_t step = item->size > 5000 ? 997 : 1;
    for (size_t i = (from + step - 1) / step * step; i < item->size; i += step) {
        item->start[i] = (unsigned char)(item->mark + i);
    }
    if (item->size > 0) {
        item->start[item->size - 1] = item->mark;
    }
}

static void check(const Item *item, size_t size) {
    const size_t step = item->size > 5000 ? 997 : 1;
    for (size_t i = 0; i < size && i + 1 < item->size; i += step) {
        if (item->start[i] != (unsigned char)(item->mark + i)) {
            stop("a block was changed");
        }
    }
    if (size == item->size && size > 0 && item->start[size - 1] != item->mark) {
        stop("the end of a block was changed");
    }
}

static size_t randomSize(unsigned *state) {
    const unsigned kind = next(state) % 1000;
    return next(state) % (kind < 700 ? 200 : kind < 950 ? 5000 : kind < 998 ? 100000 : 3000000);
}

static void make(Item *item, unsigned *state) {
    item->size = randomSize(state);
    item->mark = (unsigned char)next(state);
    const unsigned kind = next(state) % 8;
    if (kind == 0) {
        item->start = calloc(1, item->size);
        for (size_t i = 0; i < item->size; ++i) {
            if (item->start[i] != 0) {
                stop("calloc gives other bytes than zero");
            }
        }
#ifndef _WIN32
    } else if (kind == 1) {
        const size_t alignment = (size_t)16 << next(state) % (next(state) % 50 == 0 ? 20 : 9);
        if (posix_memalign((void **)&item->start, alignment, item->size) != 0 || (uintptr_t)item->start % alignment != 0) {
            stop("the alignment");
        }
#endif
    } else {
        item->start = malloc(item->size);
#if defined(_WIN32) && !defined(_WIN64)
        const size_t usual = 8;
#else
        const size_t usual = 16;
#endif
        if ((uintptr_t)item->start % usual != 0) {
            stop("the usual alignment");
        }
    }
    fill(item, 0);
}

static void drop(Item *item) {
    if (item->start != 0) {
        check(item, item->size);
        free(item->start);
        item->start = 0;
    }
}

#ifndef _WIN32
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Item shared[SharedCount];

/// Puts the item in place of another one, which a different thread has made.
static void trade(Item *item, unsigned *state) {
    Item *const other = &shared[next(state) % SharedCount];
    pthread_mutex_lock(&lock);
    const Item kept = *other;
    *other = *item;
    *item = kept;
    pthread_mutex_unlock(&lock);
}
#endif

static void *work(void *seed) {
    unsigned state = 1234567u * (unsigned)(uintptr_t)seed;
    Item *const items = calloc(SlotCount, sizeof(Item));
    for (int round = 0; round < Rounds; ++round) {
        Item *const item = &items[next(&state) % SlotCount];
        const unsigned kind = next(&state) % 8;
        if (item->start != 0 && kind == 0) {
            const size_t old = item->size;
            const size_t size = 1 + randomSize(&state);
            check(item, old);
            Item changed = {realloc(item->start, size), size, item->mark};
            const Item before = {changed.start, old, item->mark};
            // The last byte is only a mark for the old size.
            check(&before, size < old ? size : old);
            fill(&changed, 0);
            *item = changed;
#ifndef _WIN32
        } else if (kind == 1) {
            trade(item, &state);
#endif
        } else if (item->start != 0) {
            drop(item);
        } else {
            make(item, &state);
        }
    }
    for (int i = 0; i < SlotCount; ++i) {
        drop(&items[i]);
    }
    free(items);
    return 0;
}

static void checkCopies(void) {
    static unsigned char from[700], to[700], wanted[700];
    unsigned state = 99;
    for (size_t size = 0; size < 300; ++size) {
        for (size_t place = 0; place < 40; ++place) {
            const size_t source = place * 7 % 33, target = place;
            for (size_t i = 0; i < sizeof(from); ++i) {
                from[i] = (unsigned char)next(&state);
                wanted[i] = to[i] = (unsigned char)(i * 3);
            }
            for (size_t i = 0; i < size; ++i) {
                wanted[target + i] = from[source + i];
            }
            if (memcpy(to + target, from + source, size) != to + target || memcmp(to, wanted, sizeof(to)) != 0) {
                stop("memcpy");
            }
            for (size_t i = 0; i < size; ++i) {
                wanted[target + i] = 0xEE;
            }
            if (memset(to + target, 0xEE, size) != to + target || memcmp(to, wanted, sizeof(to)) != 0) {
                stop("memset");
            }
            // Within the same bytes, to both sides.
            memcpy(to, from, sizeof(to));
            memmove(to + target, to + source, size);
            for (size_t i = 0; i < sizeof(to); ++i) {
                if (to[i] != (i >= target && i < target + size ? from[source + i - target] : from[i])) {
                    stop("memmove");
                }
            }
            memcpy(to + target, from + source, size);
            if (memcmp(to + target, from + source, size) != 0) {
                stop("memcmp of the same");
            }
            if (size > 0) {
                const size_t at = next(&state) % size;
                to[target + at] ^= 0x81;
                const int isLess = to[target + at] < from[source + at];
                to[target + size - 1] ^= at + 1 < size;
                if ((memcmp(to + target, from + source, size) < 0) != isLess) {
                    stop("memcmp");
                }
            }
        }
    }
    // Lengths for which processors have an instruction.
    unsigned char *const large = malloc(300000), *const copy = malloc(300000);
    for (size_t size = 1000; size < 280000; size = size * 5 / 3 + 1) {
        for (size_t i = 0; i < 300000; ++i) {
            large[i] = (unsigned char)(i * 31 + (i >> 8));
        }
        memset(copy, 7, 300000);
        memcpy(copy + 13, large + 5, size);
        memmove(large + 100, large + 3, size);
        memmove(large + 40, large + 100, size);
        for (size_t i = 0; i < size; ++i) {
            const unsigned char right = (unsigned char)((i + 3) * 31 + ((i + 3) >> 8));
            if (large[40 + i] != right || copy[11 + i] != (i < 2 ? 7 : right)) {
                stop("a long copy");
            }
        }
        if (copy[12] != 7 || copy[13 + size] != 7) {
            stop("the bytes around a long copy");
        }
    }
    free(large);
    free(copy);
}

int main(void) {
    checkCopies();
    printf("copies\n");
    work((void *)1);
    printf("one thread\n");
#ifndef _WIN32
    for (int round = 0; round < 3; ++round) {
        pthread_t threads[5];
        for (uintptr_t i = 0; i < 5; ++i) {
            pthread_create(&threads[i], 0, work, (void *)(i + 10 * (uintptr_t)round + 2));
        }
        if (round == 1) {
            pthread_mutex_lock(&lock); // So that no other thread holds it in the new process.
            const pid_t child = fork();
            pthread_mutex_unlock(&lock);
            if (child == 0) {
                work((void *)77);
                _exit(5);
            }
            int state = 0;
            waitpid(child, &state, 0);
            if (!WIFEXITED(state) || WEXITSTATUS(state) != 5) {
                stop("the second process");
            }
        }
        for (int i = 0; i < 5; ++i) {
            pthread_join(threads[i], 0);
        }
    }
    for (int i = 0; i < SharedCount; ++i) {
        drop(&shared[i]);
    }
    void *aligned = 0;
    if (posix_memalign(&aligned, (size_t)8 << 20, 100) != 0 || (uintptr_t)aligned % ((size_t)8 << 20) != 0) {
        stop("a very large alignment");
    }
    memset(aligned, 1, 100);
    aligned = realloc(aligned, 5000000);
    if (((char *)aligned)[99] != 1) {
        stop("a changed size with a very large alignment");
    }
    free(aligned);
#endif
    // Too much, as the processor sees it and as the compiler cannot.
    volatile size_t much = SIZE_MAX / 2 + 10;
    void *volatile made = malloc(much);
    void *volatile zero = calloc(much, 4);
    if (made != 0 || zero != 0) {
        stop("too much memory");
    }
    printf("all threads\n");
    return 0;
}

// prints:
// copies
// one thread
// all threads
