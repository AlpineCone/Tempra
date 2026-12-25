// The functions of C that copy, fill and compare bytes. They stand in for those of musl, which
// need long to begin, while most copies are short.
#include <stddef.h>
#include <stdint.h>

typedef uint16_t Two __attribute__((aligned(1), may_alias));
typedef uint32_t Four __attribute__((aligned(1), may_alias));
typedef uint64_t Eight __attribute__((aligned(1), may_alias));
typedef uint8_t Sixteen __attribute__((vector_size(16), aligned(1), may_alias));

#define isUnlikely(condition) __builtin_expect(condition, 0)

/// From this many bytes on, the processor copies and fills faster by itself.
#define LongCopy 2048

static void copyWithProcessor(char *to, const char *from, size_t size) {
#ifdef __x86_64__
    __asm__ volatile("rep movsb" : "+D"(to), "+S"(from), "+c"(size) : : "memory");
#endif
}

/// Copies bytes, also between places that overlap. Everything up to 128 bytes is read before
/// something is written.
void *memmove(void *target, const void *source, size_t size) {
    char *to = target;
    const char *from = source;
    if (size <= 16) {
        if (size >= 8) {
            const uint64_t first = *(const Eight *)from, last = *(const Eight *)(from + size - 8);
            *(Eight *)to = first;
            *(Eight *)(to + size - 8) = last;
        } else if (size >= 4) {
            const uint32_t first = *(const Four *)from, last = *(const Four *)(from + size - 4);
            *(Four *)to = first;
            *(Four *)(to + size - 4) = last;
        } else if (size >= 2) {
            const uint16_t first = *(const Two *)from, last = *(const Two *)(from + size - 2);
            *(Two *)to = first;
            *(Two *)(to + size - 2) = last;
        } else if (size == 1) {
            *to = *from;
        }
        return target;
    }
    const Sixteen first = *(const Sixteen *)from, last = *(const Sixteen *)(from + size - 16);
    if (size <= 32) {
        *(Sixteen *)to = first;
        *(Sixteen *)(to + size - 16) = last;
        return target;
    }
    const Sixteen second = *(const Sixteen *)(from + 16), third = *(const Sixteen *)(from + size - 32);
    if (size <= 64) {
        *(Sixteen *)to = first;
        *(Sixteen *)(to + 16) = second;
        *(Sixteen *)(to + size - 32) = third;
        *(Sixteen *)(to + size - 16) = last;
        return target;
    }
    const Sixteen start3 = *(const Sixteen *)(from + 32), start4 = *(const Sixteen *)(from + 48);
    const Sixteen end3 = *(const Sixteen *)(from + size - 64), end4 = *(const Sixteen *)(from + size - 48);
    if (size > 128) {
        if ((uintptr_t)to - (uintptr_t)from >= size) {
            // Forward. The first and the last bytes are written in the end.
            size_t done = 64 - ((uintptr_t)to & 15);
            const size_t end = size - 64;
#ifdef __x86_64__
            if (size >= LongCopy && (uintptr_t)from - (uintptr_t)to >= size) {
                copyWithProcessor(to + done, from + done, end - done);
                done = end;
            }
#endif
            for (; done < end; done += 64) {
                const Sixteen a = *(const Sixteen *)(from + done), b = *(const Sixteen *)(from + done + 16);
                const Sixteen c = *(const Sixteen *)(from + done + 32), d = *(const Sixteen *)(from + done + 48);
                *(Sixteen *)(to + done) = a;
                *(Sixteen *)(to + done + 16) = b;
                *(Sixteen *)(to + done + 32) = c;
                *(Sixteen *)(to + done + 48) = d;
            }
        } else {
            size_t left = size - 64 + (-(uintptr_t)(to + size) & 15);
            for (; left > 64; left -= 64) {
                const Sixteen a = *(const Sixteen *)(from + left - 16), b = *(const Sixteen *)(from + left - 32);
                const Sixteen c = *(const Sixteen *)(from + left - 48), d = *(const Sixteen *)(from + left - 64);
                *(Sixteen *)(to + left - 16) = a;
                *(Sixteen *)(to + left - 32) = b;
                *(Sixteen *)(to + left - 48) = c;
                *(Sixteen *)(to + left - 64) = d;
            }
        }
    }
    *(Sixteen *)to = first;
    *(Sixteen *)(to + 16) = second;
    *(Sixteen *)(to + 32) = start3;
    *(Sixteen *)(to + 48) = start4;
    *(Sixteen *)(to + size - 64) = end3;
    *(Sixteen *)(to + size - 48) = end4;
    *(Sixteen *)(to + size - 32) = third;
    *(Sixteen *)(to + size - 16) = last;
    return target;
}

void *memcpy(void *restrict target, const void *restrict source, size_t size) __attribute__((alias("memmove")));

void *memset(void *target, int value, size_t size) {
    char *to = target;
    const uint64_t bytes = (uint8_t)value * 0x0101010101010101ull;
    if (size <= 16) {
        if (size >= 8) {
            *(Eight *)to = bytes;
            *(Eight *)(to + size - 8) = bytes;
        } else if (size >= 4) {
            *(Four *)to = (uint32_t)bytes;
            *(Four *)(to + size - 4) = (uint32_t)bytes;
        } else if (size >= 2) {
            *(Two *)to = (uint16_t)bytes;
            *(Two *)(to + size - 2) = (uint16_t)bytes;
        } else if (size == 1) {
            *to = (char)value;
        }
        return target;
    }
    const Sixteen all = (Sixteen){0} + (uint8_t)value;
    *(Sixteen *)to = all;
    *(Sixteen *)(to + size - 16) = all;
    if (size <= 32) {
        return target;
    }
    *(Sixteen *)(to + 16) = all;
    *(Sixteen *)(to + size - 32) = all;
    if (size <= 64) {
        return target;
    }
    *(Sixteen *)(to + 32) = all;
    *(Sixteen *)(to + 48) = all;
    *(Sixteen *)(to + size - 64) = all;
    *(Sixteen *)(to + size - 48) = all;
    size_t done = 64 - ((uintptr_t)to & 15);
    const size_t end = size <= 128 ? 0 : size - 64;
#ifdef __x86_64__
    if (size >= LongCopy) {
        char *start = to + done;
        size_t count = end - done;
        __asm__ volatile("rep stosb" : "+D"(start), "+c"(count) : "a"(value) : "memory");
        return target;
    }
#endif
    for (; done < end; done += 64) {
        *(Sixteen *)(to + done) = all;
        *(Sixteen *)(to + done + 16) = all;
        *(Sixteen *)(to + done + 32) = all;
        *(Sixteen *)(to + done + 48) = all;
    }
    return target;
}

/// Which of two different groups of bytes comes first.
static int compareWords(uint64_t left, uint64_t right) {
    return __builtin_bswap64(left) < __builtin_bswap64(right) ? -1 : 1;
}

int memcmp(const void *first, const void *second, size_t size) {
    const char *left = first, *right = second;
    if (size < 8) {
        if (size >= 4) {
            const uint32_t a = *(const Four *)left, b = *(const Four *)right;
            const uint32_t c = *(const Four *)(left + size - 4), d = *(const Four *)(right + size - 4);
            return a != b ? compareWords(a, b) : c != d ? compareWords(c, d) : 0;
        }
        for (size_t i = 0; i < size; ++i) {
            if (left[i] != right[i]) {
                return (uint8_t)left[i] - (uint8_t)right[i];
            }
        }
        return 0;
    }
    size_t i = 0;
    for (; i + 32 <= size; i += 32) {
        const Eight *a = (const Eight *)(left + i), *b = (const Eight *)(right + i);
        if (isUnlikely(((a[0] ^ b[0]) | (a[1] ^ b[1]) | (a[2] ^ b[2]) | (a[3] ^ b[3])) != 0)) {
            break;
        }
    }
    for (; i + 8 <= size; i += 8) {
        const uint64_t a = *(const Eight *)(left + i), b = *(const Eight *)(right + i);
        if (a != b) {
            return compareWords(a, b);
        }
    }
    // The last eight, of which some were compared already.
    const uint64_t a = *(const Eight *)(left + size - 8), b = *(const Eight *)(right + size - 8);
    return a != b ? compareWords(a, b) : 0;
}

int bcmp(const void *first, const void *second, size_t size) __attribute__((alias("memcmp")));
