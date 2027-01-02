// Memory for programs. Where a program contains its C library, this is `malloc`, `free` and the
// like. On other systems, only the code in Tempra uses it, under names of its own.
//
// Every thread has a heap, so that it needs no lock for its memory. A heap takes chunks from the
// system, and divides them into pages. One or a few pages in a row are a span, whose blocks all
// have the same size. What stands about them is in the first page of the chunk, which `free` finds
// because chunks lie at multiples of their size.
//
// A block that another thread frees goes into a list of the heap that it comes from. A heap whose
// thread has ended waits for the next thread. Large blocks have a chunk of their own.
#ifdef IN_MUSL
#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include "lock.h"
#else
// The headers of the system may not be there, and they would take longer than all of this.
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
void *memcpy(void *restrict to, const void *restrict from, size_t size);
#endif

#define isLikely(condition) __builtin_expect(!!(condition), 1)
#define isUnlikely(condition) __builtin_expect(!!(condition), 0)

// The system

#ifdef IN_MUSL

typedef volatile int Lock[1];

#define setError(number) (errno = (number))

static void *mapMemory(void *wish, size_t size) {
    void *found = __mmap(wish, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    return found == MAP_FAILED ? 0 : found;
}

static void unmapMemory(void *start, size_t size) {
    const int kept = errno; // `free` leaves it alone.
    __munmap(start, size);
    errno = kept;
}

#elif defined(_WIN32)

#define setError(number) ((void)0)

typedef struct {
    void *state;
} Lock[1];

#define SYSTEM __declspec(dllimport) __stdcall

SYSTEM void *VirtualAlloc(void *start, size_t size, unsigned long kind, unsigned long access);
SYSTEM int VirtualFree(void *start, size_t size, unsigned long kind);
SYSTEM void AcquireSRWLockExclusive(void *lock);
SYSTEM unsigned char TryAcquireSRWLockExclusive(void *lock);
SYSTEM void ReleaseSRWLockExclusive(void *lock);
SYSTEM int SwitchToThread(void);
SYSTEM unsigned long FlsAlloc(void (__stdcall *atEnd)(void *));
SYSTEM int FlsSetValue(unsigned long key, void *value);
SYSTEM int FlsFree(unsigned long key);
int atexit(void (*work)(void));

#define LOCK(lock) AcquireSRWLockExclusive(lock)
#define UNLOCK(lock) ReleaseSRWLockExclusive(lock)

/// `size` is not needed to give memory back, but only all of it can go at once.
static void *mapMemory(void *wish, size_t size) {
    return VirtualAlloc(wish, size, 0x3000, 4); // Reserve and commit; reading and writing.
}

static void unmapMemory(void *start, size_t size) {
    (void)size;
    VirtualFree(start, 0, 0x8000);
}

#else

#define setError(number) ((void)0)
#ifdef __APPLE__
#define MAP_ANONYMOUS 0x1000
typedef unsigned long Key;
typedef struct {
    unsigned state;
} Lock[1];
void os_unfair_lock_lock(void *lock);
void os_unfair_lock_unlock(void *lock);
#define LOCK(lock) os_unfair_lock_lock(lock)
#define UNLOCK(lock) os_unfair_lock_unlock(lock)
#else
#define MAP_ANONYMOUS 0x20
#ifdef __ANDROID__
typedef int Key;
#else
typedef unsigned Key;
#endif
// The largest that a mutex is on any of these systems. All of them begin with zeros.
typedef struct {
    _Alignas(8) char state[64];
} Lock[1];
int pthread_mutex_lock(void *lock);
int pthread_mutex_unlock(void *lock);
#define LOCK(lock) pthread_mutex_lock(lock)
#define UNLOCK(lock) pthread_mutex_unlock(lock)
#endif
void *mmap(void *start, size_t size, int access, int kind, int file, long offset);
int munmap(void *start, size_t size);
int pthread_key_create(Key *key, void (*atEnd)(void *));
int pthread_setspecific(Key key, const void *value);
int pthread_key_delete(Key key);

static void *mapMemory(void *wish, size_t size) {
    void *found = mmap(wish, size, 3, 2 | MAP_ANONYMOUS, -1, 0);
    return found == (void *)-1 ? 0 : found;
}

static void unmapMemory(void *start, size_t size) {
    munmap(start, size);
}

#endif

#define ChunkSize ((size_t)4 << 20)
#define PageSize ((size_t)64 << 10)
#define PageCount 64
#define LargestSmall 1024          // Up to here, a table knows the class.
#define LargestBlock ((size_t)256 << 10)
#define ClassCount 52
#define HeaderSize 64              // In front of a large block.
#define KeptCount 16               // How many large blocks are kept for later,
#define KeptSize ((size_t)32 << 20) // and how large they are together.

typedef struct Block {
    struct Block *next;
} Block;

typedef struct Span {
    _Alignas(64) Block *free;      // Those that `malloc` can take.
    uint32_t used;                 // How many blocks are in use, or in the list of another thread.
    uint32_t blockSize;
    char *nextBlock;               // From here to `end`, there were no blocks yet.
    char *end;
    struct Span *previous, *next;  // In the list of the class, where only spans are that are not full.
    uint8_t class;
    uint8_t pages;
    bool isFull;
    bool isUntouched;              // Whether there are only zeros in blocks that come from here.
} Span;

typedef struct Chunk {
    struct Heap *heap;             // Null for a large block.
    size_t size;                   // All of a large block, with what stands in front.
    bool isZero;                   // Whether a large block has only zeros.
    uint64_t freePages;            // One bit for each.
    uint64_t untouchedPages;
    struct Chunk *previous, *next; // In the list of those with free pages.
    uint8_t firstPages[PageCount]; // Where the span begins that a page belongs to.
    Span spans[PageCount];
} Chunk;

typedef struct Heap {
    Span *spans[ClassCount];       // The one that gives blocks, and behind it others.
    Chunk *chunks;
    bool hasEmptyChunk;
    struct Heap *nextUnused;
    // Other threads write here.
    _Alignas(64) _Atomic(Block *) returned;
} Heap;

static const Span noSpan;
static Heap noHeap = {.spans = {[0 ... ClassCount - 1] = (Span *)&noSpan}};
static Heap firstHeap;
#ifdef IN_MUSL
__attribute__((tls_model("initial-exec")))
#endif
static _Thread_local Heap *ownHeap = &noHeap;

// Everything from here on needs the lock.
static Lock lock;
static Heap *unusedHeaps;
static bool usesFirstHeap;
static bool hasKey;
static Chunk *keptChunks[KeptCount];
static size_t keptSize;

#ifdef _WIN32
#define AT_END __stdcall
#else
#define AT_END
#endif
static void AT_END leaveHeap(void *value);

// So that the system calls `leaveHeap` at the end of a thread. A library that is unloaded has to take
// that back, and then the heaps of its threads stay as they are.
#ifdef _WIN32
static unsigned long key;
static bool isUnloaded;

static void forgetThreads(void) {
    isUnloaded = true;
    FlsFree(key); // This calls it for all threads, also for those that still run.
}

static void watchThread(Heap *heap) {
    if (!hasKey) {
        key = FlsAlloc(leaveHeap);
        hasKey = key != 0xffffffff;
        if (hasKey) {
            atexit(forgetThreads);
        }
    }
    if (hasKey) {
        FlsSetValue(key, heap);
    }
}
#else
#ifdef IN_MUSL
static pthread_key_t key;
#else
static Key key;

__attribute__((destructor)) static void forgetThreads(void) {
    if (hasKey) {
        pthread_key_delete(key);
    }
}
#endif

static void watchThread(Heap *heap) {
    if (!hasKey) {
        hasKey = pthread_key_create(&key, leaveHeap) == 0;
    }
    if (hasKey) {
        pthread_setspecific(key, heap);
    }
}
#endif

#ifdef IN_MUSL
void __malloc_atfork(int who) {
    if (who < 0) {
        LOCK(lock);
    } else if (who > 0) {
        lock[0] = 0; // The process that is new has only this thread.
    } else {
        UNLOCK(lock);
    }
}
#endif

/// By the size in units of 16 bytes: four classes up to each power of two, and one for every unit
/// up to 128 bytes.
static const uint8_t smallClasses[LargestSmall / 16 + 1] = {0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 8, 9, 9, 10, 10, 11, 11,
    [17 ... 20] = 12, [21 ... 24] = 13, [25 ... 28] = 14, [29 ... 32] = 15, [33 ... 40] = 16, [41 ... 48] = 17, [49 ... 56] = 18,
    [57 ... 64] = 19};

static unsigned classOf(size_t size) {
    if (size <= LargestSmall) {
        return smallClasses[(size + 15) / 16];
    }
    const unsigned power = 63 - (unsigned)__builtin_clzll(size - 1);
    return 8 + (power - 7) * 4 + ((size - 1) >> (power - 2) & 3);
}

static size_t sizeOfClass(unsigned class) {
    return class < 8 ? (class + 1) * 16 : (size_t)(5 + class % 4) << (5 + (class - 8) / 4);
}

static unsigned pagesOfClass(unsigned class) {
    const size_t size = sizeOfClass(class);
    return size <= PageSize / 8 ? 1 : (unsigned)((size * (size <= PageSize ? 8 : 4) + PageSize - 1) / PageSize);
}

/// Asks the system for memory so that `offset` bytes behind its start is a multiple of `alignment`.
static void *map(size_t size, size_t alignment, size_t offset) {
    // The place below the last one is often free, and then nothing has to be cut off.
    static _Atomic(uintptr_t) lastPlace;
    const uintptr_t last = __c11_atomic_load(&lastPlace, __ATOMIC_RELAXED);
    const uintptr_t distance = (size + ChunkSize - 1) & -ChunkSize;
    void *wish = last > distance ? (void *)(last - distance) : 0;
    char *found = mapMemory(wish, size);
#ifdef _WIN32
    // Here the wish is an order.
    if (found == 0) {
        found = mapMemory(0, size);
    }
#endif
    if (found == 0) {
        return 0;
    }
    if (((uintptr_t)found + offset) % alignment == 0) {
        __c11_atomic_store(&lastPlace, (uintptr_t)found, __ATOMIC_RELAXED);
        return found;
    }
    unmapMemory(found, size);
#ifdef _WIN32
    // Nothing can be cut off either, so this looks for a place that is large enough and asks again.
    for (int tries = 0; tries < 100; ++tries) {
        found = VirtualAlloc(0, size + alignment, 0x2000, 1); // Only reserved, without access.
        if (found == 0) {
            return 0;
        }
        const size_t before = -((uintptr_t)found + offset) % alignment;
        unmapMemory(found, 0);
        found = mapMemory(found + before, size);
        if (found != 0) {
            __c11_atomic_store(&lastPlace, (uintptr_t)found & -ChunkSize, __ATOMIC_RELAXED);
            return found;
        }
    }
    return 0;
#else
    found = mapMemory(0, size + alignment);
    if (found == 0) {
        return 0;
    }
    const size_t before = -((uintptr_t)found + offset) % alignment;
    if (before != 0) {
        unmapMemory(found, before);
    }
    if (before != alignment) {
        unmapMemory(found + before + size, alignment - before);
    }
    __c11_atomic_store(&lastPlace, (uintptr_t)(found + before) & -ChunkSize, __ATOMIC_RELAXED);
    return found + before;
#endif
}

static Chunk *chunkOf(const void *block) {
    return (Chunk *)((uintptr_t)block & ~(ChunkSize - 1));
}

static Span *spanOf(Chunk *chunk, const void *block) {
    return &chunk->spans[chunk->firstPages[(uintptr_t)block / PageSize % PageCount]];
}

// Large blocks

static size_t offsetOf(const void *block) {
    const size_t offset = (uintptr_t)block & (ChunkSize - 1);
    return offset == 0 ? ChunkSize : offset;
}

static void *allocateLarge(size_t size, size_t alignment) {
    // With a large alignment, the block begins one chunk later than what stands about it.
    const size_t offset = alignment >= ChunkSize ? ChunkSize : alignment > HeaderSize ? alignment : HeaderSize;
    if (size > PTRDIFF_MAX - ChunkSize - alignment) {
        setError(ENOMEM);
        return 0;
    }
    const size_t whole = (size + offset + PageSize - 1) & -PageSize;
    Chunk *chunk = 0;
    if (alignment < ChunkSize && whole <= KeptSize) {
        LOCK(lock);
        for (int i = 0; i < KeptCount; ++i) {
            if (keptChunks[i] != 0 && keptChunks[i]->size >= whole && keptChunks[i]->size - whole <= whole / 2) {
                chunk = keptChunks[i];
                keptChunks[i] = 0;
                keptSize -= chunk->size;
                break;
            }
        }
        UNLOCK(lock);
    }
    if (chunk == 0) {
        chunk = map(whole, alignment >= ChunkSize ? alignment : ChunkSize, alignment >= ChunkSize ? ChunkSize : 0);
        if (chunk == 0) {
            setError(ENOMEM);
            return 0;
        }
        chunk->size = whole;
        chunk->isZero = true;
    }
    return (char *)chunk + offset;
}

static void freeLarge(Chunk *chunk) {
    chunk->isZero = false;
    if (chunk->size <= KeptSize / 2) {
        LOCK(lock);
        for (int i = 0; i < KeptCount && keptSize + chunk->size <= KeptSize; ++i) {
            if (keptChunks[i] == 0) {
                keptChunks[i] = chunk;
                keptSize += chunk->size;
                UNLOCK(lock);
                return;
            }
        }
        UNLOCK(lock);
    }
    unmapMemory(chunk, chunk->size);
}

#ifdef IN_MUSL
/// Null if the block cannot be changed, and is as it was.
static void *resizeLarge(void *block, Chunk *chunk, size_t size) {
    const size_t offset = offsetOf(block);
    if (size > PTRDIFF_MAX - ChunkSize) {
        return 0;
    }
    const size_t whole = (size + offset + PageSize - 1) & -PageSize;
    const size_t old = chunk->size;
    if (whole != old && __mremap(chunk, old, whole, 0) == MAP_FAILED) {
        // The system moves its pages, so nothing is copied.
        char *place = map(whole, ChunkSize, 0);
        if (place == 0) {
            return 0;
        }
        if (__mremap(chunk, old, whole, MREMAP_MAYMOVE | MREMAP_FIXED, place) == MAP_FAILED) {
            __munmap(place, whole);
            return 0;
        }
        chunk = (Chunk *)place;
    }
    chunk->size = whole;
    chunk->isZero = false;
    return (char *)chunk + offset;
}
#endif

// Spans

static void addToHeap(Heap *heap, Chunk *chunk) {
    chunk->previous = 0;
    chunk->next = heap->chunks;
    if (heap->chunks != 0) {
        heap->chunks->previous = chunk;
    }
    heap->chunks = chunk;
}

static void takeFromHeap(Heap *heap, Chunk *chunk) {
    if (chunk->previous != 0) {
        chunk->previous->next = chunk->next;
    } else {
        heap->chunks = chunk->next;
    }
    if (chunk->next != 0) {
        chunk->next->previous = chunk->previous;
    }
}

#define AllPages (~(uint64_t)1) // The first one is for the chunk itself.

static Chunk *makeChunk(Heap *heap) {
    Chunk *chunk = map(ChunkSize, ChunkSize, 0);
    if (chunk != 0) {
        chunk->heap = heap;
        chunk->freePages = AllPages;
        chunk->untouchedPages = AllPages;
        addToHeap(heap, chunk);
        heap->hasEmptyChunk = true;
    }
    return chunk;
}

/// A bit for each page where so many free ones in a row begin.
static uint64_t placesFor(uint64_t freePages, unsigned count) {
    unsigned known = 1;
    while (known < count) {
        const unsigned more = count - known < known ? count - known : known;
        freePages &= freePages >> more;
        known += more;
    }
    return freePages;
}

/// A new span at the front of the list of its class, or null.
static Span *makeSpan(Heap *heap, unsigned class) {
    const unsigned count = pagesOfClass(class);
    Chunk *chunk = heap->chunks;
    uint64_t places = 0;
    // Not all are looked at, as there can be very many whose free pages are too few.
    for (int tries = 0; chunk != 0 && tries < 16; chunk = chunk->next, ++tries) {
        places = placesFor(chunk->freePages, count);
        if (places != 0) {
            break;
        }
    }
    if (places == 0) {
        chunk = makeChunk(heap);
        if (chunk == 0) {
            return 0;
        }
        places = placesFor(chunk->freePages, count);
    }
    const unsigned first = (unsigned)__builtin_ctzll(places);
    const uint64_t taken = (((uint64_t)1 << count) - 1) << first;
    if (chunk->freePages == AllPages) {
        heap->hasEmptyChunk = false;
    }
    chunk->freePages &= ~taken;
    if (chunk->freePages == 0) {
        takeFromHeap(heap, chunk);
    }
    for (unsigned i = 0; i < count; ++i) {
        chunk->firstPages[first + i] = (uint8_t)first;
    }
    Span *span = &chunk->spans[first];
    const size_t blockSize = sizeOfClass(class);
    span->free = 0;
    span->used = 0;
    span->blockSize = (uint32_t)blockSize;
    span->nextBlock = (char *)chunk + first * PageSize;
    span->end = span->nextBlock + count * PageSize / blockSize * blockSize;
    span->class = (uint8_t)class;
    span->pages = (uint8_t)count;
    span->isFull = false;
    span->isUntouched = (chunk->untouchedPages & taken) == taken;
    chunk->untouchedPages &= ~taken;
    span->previous = 0;
    span->next = heap->spans[class] == &noSpan ? 0 : heap->spans[class];
    if (span->next != 0) {
        span->next->previous = span;
    }
    heap->spans[class] = span;
    return span;
}

static void takeFromList(Heap *heap, Span *span) {
    if (span->previous != 0) {
        span->previous->next = span->next;
    } else {
        heap->spans[span->class] = span->next == 0 ? (Span *)&noSpan : span->next;
    }
    if (span->next != 0) {
        span->next->previous = span->previous;
    }
}

/// Gives the pages of a span back whose blocks are all free.
static void removeSpan(Heap *heap, Chunk *chunk, Span *span, bool keepsChunk) {
    takeFromList(heap, span);
    if (chunk->freePages == 0) {
        addToHeap(heap, chunk);
    }
    chunk->freePages |= (((uint64_t)1 << span->pages) - 1) << (span - chunk->spans);
    if (chunk->freePages == AllPages) {
        if (keepsChunk && !heap->hasEmptyChunk) {
            heap->hasEmptyChunk = true;
        } else {
            takeFromHeap(heap, chunk);
            unmapMemory(chunk, ChunkSize);
        }
    }
}

/// The rest of `free`, when the span was full or has no used blocks any more.
static __attribute__((noinline)) void updateSpan(Heap *heap, Chunk *chunk, Span *span) {
    Span *first = heap->spans[span->class];
    if (span->isFull) {
        span->isFull = false;
        if (first == &noSpan) {
            span->previous = 0;
            span->next = 0;
            heap->spans[span->class] = span;
        } else {
            // Behind the first, which has more to give.
            span->previous = first;
            span->next = first->next;
            if (first->next != 0) {
                first->next->previous = span;
            }
            first->next = span;
        }
    }
    if (span->used == 0 && heap->spans[span->class] != span) {
        removeSpan(heap, chunk, span, true);
    }
}

static inline void freeOwn(Heap *heap, Chunk *chunk, Block *block) {
    Span *span = spanOf(chunk, block);
    block->next = span->free;
    span->free = block;
    span->isUntouched = false;
    if (isUnlikely(--span->used == 0) || isUnlikely(span->isFull)) {
        updateSpan(heap, chunk, span);
    }
}

/// Takes back what other threads have freed.
static void takeReturned(Heap *heap) {
    if (__c11_atomic_load(&heap->returned, __ATOMIC_RELAXED) == 0) {
        return;
    }
    Block *block = __c11_atomic_exchange(&heap->returned, 0, __ATOMIC_ACQUIRE);
    while (block != 0) {
        Block *next = block->next;
        freeOwn(heap, chunkOf(block), block);
        block = next;
    }
}

// Heaps

/// At the end of a thread: its heap waits for another one.
static void AT_END leaveHeap(void *value) {
#ifdef _WIN32
    if (isUnloaded) {
        return;
    }
#endif
    Heap *heap = value;
    ownHeap = &noHeap;
    takeReturned(heap);
    for (unsigned i = 0; i < ClassCount; ++i) {
        Span *span = heap->spans[i];
        if (span != &noSpan && span->used == 0) {
            removeSpan(heap, chunkOf(span), span, false);
        }
    }
    for (Chunk *chunk = heap->chunks, *next; chunk != 0; chunk = next) {
        next = chunk->next;
        if (chunk->freePages == AllPages) {
            takeFromHeap(heap, chunk);
            unmapMemory(chunk, ChunkSize);
        }
    }
    heap->hasEmptyChunk = false;
#ifdef _WIN32
    // At the end of the program, Windows stops all other threads first, even one with the lock.
    for (int tries = 0; !TryAcquireSRWLockExclusive(lock); ++tries) {
        if (tries == 1000) {
            return;
        }
        SwitchToThread();
    }
#else
    LOCK(lock);
#endif
    heap->nextUnused = unusedHeaps;
    unusedHeaps = heap;
    UNLOCK(lock);
}

/// Gives this thread its heap. Null if there is no memory.
static Heap *takeHeap(void) {
    LOCK(lock);
    Heap *heap = unusedHeaps;
    if (heap != 0) {
        unusedHeaps = heap->nextUnused;
    } else {
        if (!usesFirstHeap) {
            usesFirstHeap = true;
            heap = &firstHeap;
        } else {
            heap = mapMemory(0, sizeof(Heap));
        }
        for (unsigned i = 0; heap != 0 && i < ClassCount; ++i) {
            heap->spans[i] = (Span *)&noSpan;
        }
    }
    if (heap != 0) {
        ownHeap = heap;
        watchThread(heap);
    }
    UNLOCK(lock);
    return heap;
}

static __attribute__((noinline)) void *allocateFromClass(unsigned class) {
    Heap *heap = ownHeap;
    if (heap == &noHeap) {
        heap = takeHeap();
        if (heap == 0) {
            setError(ENOMEM);
            return 0;
        }
    }
    takeReturned(heap);
    while (true) {
        Span *span = heap->spans[class];
        if (span == &noSpan) {
            span = makeSpan(heap, class);
            if (span == 0) {
                setError(ENOMEM);
                return 0;
            }
        }
        if (span->free == 0) {
            if (span->nextBlock == span->end) {
                span->isFull = true;
                takeFromList(heap, span);
                continue;
            }
            // Only as many as fit into 4 KiB, so that the memory behind them is not touched yet.
            const size_t size = span->blockSize;
            char *block = span->nextBlock;
            size_t count = size > 2048 ? 1 : 4096 / size;
            const size_t left = (size_t)(span->end - block) / size;
            count = count < left ? count : left;
            span->free = (Block *)block;
            for (; count > 1; --count) {
                ((Block *)block)->next = (Block *)(block + size);
                block += size;
            }
            ((Block *)block)->next = 0;
            span->nextBlock = block + size;
        }
        Block *block = span->free;
        span->free = block->next;
        ++span->used;
        return block;
    }
}

static inline void *allocateFast(unsigned class) {
    Span *span = ownHeap->spans[class];
    Block *block = span->free;
    if (isUnlikely(block == 0)) {
        return allocateFromClass(class);
    }
    span->free = block->next;
    ++span->used;
    return block;
}

static __attribute__((noinline)) void *allocateOther(size_t size) {
    return size <= LargestBlock ? allocateFast(classOf(size)) : allocateLarge(size, 1);
}

static __attribute__((noinline)) void freeOther(Chunk *chunk, Block *block) {
    if (((uintptr_t)block & (ChunkSize - 1)) == 0) {
        if (block != 0) {
            freeLarge((Chunk *)((char *)block - ChunkSize));
        }
        return;
    }
    Heap *owner = chunk->heap;
    if (owner == 0) {
        freeLarge(chunk);
        return;
    }
    Block *others = __c11_atomic_load(&owner->returned, __ATOMIC_RELAXED);
    do {
        block->next = others;
    } while (!__c11_atomic_compare_exchange_weak(&owner->returned, &others, block, __ATOMIC_RELEASE, __ATOMIC_RELAXED));
}

// What the program calls

void *tempraAllocate(size_t size) {
    if (isLikely(size <= LargestSmall)) {
        return allocateFast(smallClasses[(size + 15) / 16]);
    }
    return allocateOther(size);
}

void tempraFree(void *block) {
    Chunk *chunk = chunkOf(block);
    Heap *heap = ownHeap;
    if (isUnlikely(chunk == block) || isUnlikely(chunk->heap != heap)) {
        freeOther(chunk, block);
        return;
    }
    freeOwn(heap, chunk, block);
}

static size_t usableSize(void *block) {
    Chunk *chunk = chunkOf(block);
    if (chunk == block) {
        return ((Chunk *)((char *)block - ChunkSize))->size - ChunkSize;
    }
    return chunk->heap == 0 ? chunk->size - offsetOf(block) : spanOf(chunk, block)->blockSize;
}

void *tempraReallocate(void *block, size_t size) {
    if (block == 0) {
        return tempraAllocate(size);
    }
    const size_t old = usableSize(block);
    if (size <= old && size >= old / 2 && (size > LargestBlock || old <= LargestBlock)) {
        return block;
    }
#ifdef IN_MUSL
    Chunk *chunk = chunkOf(block);
    if (chunk != block && chunk->heap == 0 && size > LargestBlock) {
        void *resized = resizeLarge(block, chunk, size);
        if (resized != 0) {
            return resized;
        }
    }
#endif
    void *made = tempraAllocate(size);
    if (made != 0) {
        memcpy(made, block, size < old ? size : old);
        tempraFree(block);
    }
    return made;
}

#ifdef IN_MUSL

/// Whether there are only zeros in a new block, except where the next one was named.
static bool isZero(void *block) {
    Chunk *chunk = chunkOf(block);
    return chunk->heap == 0 ? chunk->isZero : spanOf(chunk, block)->isUntouched;
}

void *__libc_calloc(size_t count, size_t size) {
    size_t whole;
    if (__builtin_mul_overflow(count, size, &whole)) {
        setError(ENOMEM);
        return 0;
    }
    void *block = tempraAllocate(whole);
    if (block != 0) {
        return memset(block, 0, whole > sizeof(Block) && (whole > 128) && isZero(block) ? sizeof(Block) : whole);
    }
    return block;
}

static void *allocateAligned(size_t alignment, size_t size) {
    if ((alignment & (alignment - 1)) != 0) {
        setError(EINVAL);
        return 0;
    }
    if (alignment <= 16) {
        return tempraAllocate(size);
    }
    if (size <= LargestBlock && alignment <= PageSize) {
        unsigned class = classOf(size < alignment ? alignment : size);
        while (class < ClassCount && sizeOfClass(class) % alignment != 0) {
            ++class;
        }
        if (class < ClassCount) {
            return allocateFast(class);
        }
    }
    return allocateLarge(size, alignment);
}

static size_t usableSizeOrZero(void *block) {
    return block == 0 ? 0 : usableSize(block);
}

// musl calls these itself, and a program can have its own of the others.
weak_alias(tempraAllocate, __libc_malloc);
weak_alias(tempraFree, __libc_free);
weak_alias(tempraReallocate, __libc_realloc);
weak_alias(tempraAllocate, malloc);
weak_alias(tempraFree, free);
weak_alias(tempraReallocate, realloc);
weak_alias(__libc_calloc, calloc);
weak_alias(allocateAligned, aligned_alloc);
weak_alias(usableSizeOrZero, malloc_usable_size);

#endif
