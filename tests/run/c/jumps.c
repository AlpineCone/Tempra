#include <setjmp.h>

static jmp_buf here;

int countJumps(void) {
    volatile int count = 0;
    if (setjmp(here) < 3) {
        ++count;
        longjmp(here, count);
    }
    return count;
}

static void goDeeper(int left, int value) {
    if (left == 0) {
        longjmp(here, value);
    }
    goDeeper(left - 1, value);
}

int jumpFromDeep(int value) {
    const int got = setjmp(here);
    if (got == 0) {
        goDeeper(5, value);
    }
    return got;
}
