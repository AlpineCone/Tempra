#include_next <bits/syscall.h>
// Those with a number of 64 bits, which other systems with 32 bits have too.
#define __NR_clock_gettime64 403
#define __NR_clock_nanosleep_time64 407
#define __NR__llseek 140
#define SYS__llseek 140
#define SYS_clock_gettime64 403
#define SYS_clock_nanosleep_time64 407
