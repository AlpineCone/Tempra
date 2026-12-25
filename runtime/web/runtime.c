// What programs for the web need besides musl and compiler-rt: the start of a program, and what a
// system does elsewhere. The functions of the module `tempra` are in start.js.
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include "libc.h"
#include "pthread_impl.h"
#include "syscall.h"

#define IMPORT(name) __attribute__((import_module("tempra"), import_name(name)))
#define EXPORT(name) __attribute__((export_name(name)))

IMPORT("write") int tempraWrite(int file, const void* data, size_t size);
IMPORT("now") double tempraNow(int clock);
IMPORT("random") void tempraRandom(void* place, size_t size);
IMPORT("end") _Noreturn void tempraEnd(int code);
// Files exist only in Node. These return a negative number of an error, as in Linux.
IMPORT("open") int tempraOpen(const char* path, size_t size, int flags, int mode);
IMPORT("read") int tempraRead(int file, void* place, size_t size);
IMPORT("seek") double tempraSeek(int file, double distance, int origin);
IMPORT("close") int tempraClose(int file);

IMPORT("argumentSize") size_t tempraArgumentSize(int index);
IMPORT("argument") void tempraArgument(int index, char* place);

_Alignas(16) unsigned char __tempra_thread[sizeof(struct pthread)];

// ----------------------------------------------------------------------- memory

enum { PageSize = 4096, LargePage = 65536 };

/// Pages that nobody uses. This stands at the start of them, in the order of the addresses.
struct Free {
    struct Free* next;
    size_t size;
};
static struct Free* firstFree;

/// Pages cannot be given back to the browser, so they are kept for the next one who asks.
static void freePages(uintptr_t start, size_t size) {
    struct Free** place = &firstFree;
    struct Free* before = NULL;
    while (*place != NULL && (uintptr_t)*place < start) {
        before = *place;
        place = &before->next;
    }
    struct Free* made = (struct Free*)start;
    made->next = *place;
    made->size = size;
    *place = made;
    if (made->next != NULL && start + size == (uintptr_t)made->next) {
        made->size += made->next->size;
        made->next = made->next->next;
    }
    if (before != NULL && (uintptr_t)before + before->size == start) {
        before->size += made->size;
        before->next = made->next;
    }
}

static void* takePages(size_t size) {
    for (struct Free** place = &firstFree; *place != NULL; place = &(*place)->next) {
        struct Free* found = *place;
        if (found->size >= size) {
            // From the end, so that the rest stays where it is.
            found->size -= size;
            void* result = (char*)found + found->size;
            if (found->size == 0) {
                *place = found->next;
            }
            return memset(result, 0, size);
        }
    }
    const size_t count = (size + LargePage - 1) / LargePage;
    const size_t before = __builtin_wasm_memory_grow(0, count);
    if (before == SIZE_MAX) {
        return NULL;
    }
    const uintptr_t start = before * LargePage;
    if (count * LargePage > size) {
        freePages(start + size, count * LargePage - size);
    }
    return (void*)start;
}

static long map(size_t size, long flags, long file) {
    if (size == 0 || size > PTRDIFF_MAX || !(flags & MAP_ANONYMOUS) || (flags & MAP_FIXED)) {
        return flags & MAP_ANONYMOUS ? -EINVAL : -ENODEV;
    }
    void* result = takePages((size + PageSize - 1) & -(size_t)PageSize);
    return result == NULL ? -ENOMEM : (long)result;
}

static long remap(uintptr_t start, size_t before, size_t size, long flags) {
    before = (before + PageSize - 1) & -(size_t)PageSize;
    size = (size + PageSize - 1) & -(size_t)PageSize;
    if (size <= before) {
        if (size < before) {
            freePages(start + size, before - size);
        }
        return (long)start;
    }
    if (!(flags & MREMAP_MAYMOVE) || size > PTRDIFF_MAX) {
        return -ENOMEM;
    }
    void* result = takePages(size);
    if (result == NULL) {
        return -ENOMEM;
    }
    memcpy(result, (void*)start, before);
    freePages(start, before);
    return (long)result;
}

// ----------------------------------------------------------------- everything else

static long tellTime(clockid_t clock, struct timespec* result) {
    const double now = tempraNow(clock == CLOCK_REALTIME);
    result->tv_sec = (time_t)(now / 1e3);
    result->tv_nsec = (long)((now - (double)result->tv_sec * 1e3) * 1e6);
    return 0;
}

/// A page cannot wait without being busy.
static long waitFor(clockid_t clock, int flags, const struct timespec* wanted) {
    const double time = (double)wanted->tv_sec * 1e3 + (double)wanted->tv_nsec / 1e6;
    const double end = flags & TIMER_ABSTIME ? time : tempraNow(clock == CLOCK_REALTIME) + time;
    while (tempraNow(clock == CLOCK_REALTIME) < end) {
    }
    return 0;
}

long __tempra_syscall(long number, long a, long b, long c, long d, long e, long f) {
    switch (number) {
    case SYS_write:
    case SYS_writev: {
        const struct iovec whole = {(void*)b, c};
        const struct iovec* parts = number == SYS_write ? &whole : (const struct iovec*)b;
        size_t size = 0;
        for (long i = 0; i < (number == SYS_write ? 1 : c); ++i) {
            const int done = parts[i].iov_len == 0 ? 0 : tempraWrite(a, parts[i].iov_base, parts[i].iov_len);
            if (done < 0) {
                return size == 0 ? done : (long)size;
            }
            size += (size_t)done;
        }
        return size;
    }
    case SYS_read: return c == 0 ? 0 : tempraRead(a, (void*)b, c);
    case SYS_readv: {
        const struct iovec* parts = (const struct iovec*)b;
        long size = 0;
        for (long i = 0; i < c; ++i) {
            const int done = parts[i].iov_len == 0 ? 0 : tempraRead(a, parts[i].iov_base, parts[i].iov_len);
            if (done < 0) {
                return size == 0 ? done : size;
            }
            size += done;
            if ((size_t)done < parts[i].iov_len) {
                break;
            }
        }
        return size;
    }
    case SYS_openat: return a == AT_FDCWD || *(const char*)b == '/' ? tempraOpen((const char*)b, strlen((const char*)b), c, d) : -ENOSYS;
    case SYS_close: return tempraClose(a);
    case SYS__llseek: {
        const double place = tempraSeek(a, (double)((long long)b << 32 | (unsigned long)c), e);
        if (place < 0) {
            return (long)place;
        }
        *(long long*)d = (long long)place;
        return 0;
    }
    case SYS_mmap: return map(b, d, e);
    case SYS_mremap: return remap(a, b, c, d);
    case SYS_munmap:
        if (b != 0) {
            freePages(a, ((size_t)b + PageSize - 1) & -(size_t)PageSize);
        }
        return 0;
    case SYS_madvise:
    case SYS_mprotect:
    case SYS_sched_yield:
    case SYS_futex: return 0; // Nobody else could wake this up.
    case SYS_clock_gettime64: return tellTime(a, (struct timespec*)b);
    case SYS_clock_nanosleep_time64: return waitFor(a, b, (const struct timespec*)c);
    case SYS_getrandom: tempraRandom((void*)a, b); return b;
    case SYS_getpid:
    case SYS_gettid: return 1;
    case SYS_exit:
    case SYS_exit_group: tempraEnd(a);
    default: return -ENOSYS;
    }
}

// ---------------------------------------------------------------------- output

// For the web, Clang turns calls that print no floats into calls of smaller functions, which exist only
// in Emscripten.
int iprintf(const char* format, ...) {
    va_list values;
    va_start(values, format);
    const int count = vprintf(format, values);
    va_end(values);
    return count;
}

int fiprintf(FILE* file, const char* format, ...) {
    va_list values;
    va_start(values, format);
    const int count = vfprintf(file, format, values);
    va_end(values);
    return count;
}

int siprintf(char* place, const char* format, ...) {
    va_list values;
    va_start(values, format);
    const int count = vsprintf(place, format, values);
    va_end(values);
    return count;
}

int __small_printf(const char*, ...) __attribute__((alias("iprintf")));
int __small_fprintf(FILE*, const char*, ...) __attribute__((alias("fiprintf")));
int __small_sprintf(char*, const char*, ...) __attribute__((alias("siprintf")));

// ------------------------------------------------------------------------ start

int program(int count, char** values) __asm__("main");
void __wasm_call_ctors(void);

/// Runs `main`. What the page calls after that is still a part of the program.
EXPORT("tempraStart") int tempraStart(int count) {
    static size_t noFacts[2];
    static char* noNames[1];
    struct pthread* self = (struct pthread*)__tempra_thread;
    self->self = self->next = self->prev = self;
    self->tid = 1;
    self->locale = &libc.global_locale;
    self->robust_list.head = &self->robust_list.head;
    libc.auxv = noFacts;
    libc.page_size = PageSize;
    __environ = noNames;
    __wasm_call_ctors();
    char** values = calloc((size_t)count + 1, sizeof(char*));
    for (int i = 0; i < count; ++i) {
        values[i] = calloc(tempraArgumentSize(i) + 1, 1);
        tempraArgument(i, values[i]);
    }
    if (count > 0) {
        __progname = __progname_full = values[0];
    }
    const int code = program(count, values);
    fflush(NULL);
    return code;
}

/// Ends the program, when nothing is left that could call it.
EXPORT("tempraFinish") void tempraFinish(int code) { exit(code); }

/// For what comes from the page, such as a text.
EXPORT("tempraAllocate") void* tempraAllocate(size_t size) { return malloc(size); }
