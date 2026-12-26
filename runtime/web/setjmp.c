// WebAssembly cannot go back to an earlier place in the stack, but it has exceptions. LLVM turns
// 'setjmp' and 'longjmp' into calls of the functions below, and catches what the last one throws.
#include <setjmp.h>
#include <stdint.h>

struct Jump {
    void* function; // One call of the function with 'setjmp'.
    uint32_t place; // Which 'setjmp' in it, from 1.
    // Generated code reads these two, so they keep their order.
    struct {
        void* jump;
        int value;
    } thrown;
};
_Static_assert(sizeof(struct Jump) <= sizeof(jmp_buf), "the C library has to leave enough room");

void __wasm_setjmp(void* jump, uint32_t place, void* function) {
    struct Jump* const known = jump;
    known->function = function;
    known->place = place;
}

/// The number of the 'setjmp' in this call of a function, or 0 for one of another function.
uint32_t __wasm_setjmp_test(void* jump, void* function) {
    const struct Jump* const known = jump;
    return known->function == function ? known->place : 0;
}

void __wasm_longjmp(void* jump, int value) {
    struct Jump* const known = jump;
    known->thrown.jump = jump;
    known->thrown.value = value == 0 ? 1 : value;
    __builtin_wasm_throw(1, &known->thrown); // 0 is an exception of C++.
}

__asm__(".globl __c_longjmp\n"
        ".tagtype __c_longjmp i32\n"
        "__c_longjmp:\n");
