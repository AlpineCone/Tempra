// The functions that programs need besides compiler-rt.
typedef unsigned __int128 UInt128;
#if __LDBL_MANT_DIG__ == 113
typedef long double Float128;
#else
typedef __float128 Float128;
#endif

/// The rest of a division of numbers with 128 bits. On most systems, `long double` is
/// shorter, so that `fmodl` cannot do this.
Float128 __tempra_remainder128(Float128 a, Float128 b) {
    union Number {
        Float128 value;
        UInt128 bits;
    } x = {.value = a}, y = {.value = b};
    const UInt128 one = 1;
    const UInt128 sign = x.bits & one << 127;
    int exponentX = (int)(x.bits >> 112 & 0x7fff);
    int exponentY = (int)(y.bits >> 112 & 0x7fff);
    UInt128 digitsX = x.bits & ((one << 112) - 1);
    UInt128 digitsY = y.bits & ((one << 112) - 1);
    if (exponentX == 0x7fff || (exponentY == 0 && digitsY == 0) || b != b) {
        return (a * b) / (a * b); // Not a number.
    }
    if (exponentY == 0x7fff) {
        return a;
    }
    // The first digit is not stored, except that very small numbers have none.
    if (exponentX != 0) {
        digitsX |= one << 112;
    } else {
        exponentX = 1;
    }
    if (exponentY != 0) {
        digitsY |= one << 112;
    } else {
        exponentY = 1;
        while (digitsY >> 112 == 0) {
            digitsY <<= 1;
            --exponentY;
        }
    }
    // Long division, of which only the rest is kept.
    for (; exponentX > exponentY; --exponentX) {
        if (digitsX >= digitsY) {
            digitsX -= digitsY;
        }
        digitsX <<= 1;
    }
    if (exponentX == exponentY && digitsX >= digitsY) {
        digitsX -= digitsY;
    }
    if (digitsX == 0) {
        x.bits = sign;
        return x.value;
    }
    while (digitsX >> 112 == 0) {
        digitsX <<= 1;
        --exponentX;
    }
    if (exponentX > 0) {
        x.bits = sign | (UInt128)exponentX << 112 | (digitsX & ((one << 112) - 1));
    } else {
        x.bits = sign | digitsX >> (1 - exponentX);
    }
    return x.value;
}

#ifdef __ARM_EABI__
// Tables for exceptions name these, and only the library of C++ has real ones, which come first.
__attribute__((weak)) void __aeabi_unwind_cpp_pr0(void) {}
__attribute__((weak)) void __aeabi_unwind_cpp_pr1(void) {}
__attribute__((weak)) void __aeabi_unwind_cpp_pr2(void) {}
#endif
