// The parts of musl that depend on the processor, for programs on the web. There is no system to
// call, so runtime/web/runtime.c does what it can itself and says no to everything else.
// None of those that take a number with 64 bits exists here.
#define __SYSCALL_LL_E(x) ((long)(x))
#define __SYSCALL_LL_O(x) ((long)(x))

long __tempra_syscall(long number, long a, long b, long c, long d, long e, long f);

static inline long __syscall0(long n) { return __tempra_syscall(n, 0, 0, 0, 0, 0, 0); }
static inline long __syscall1(long n, long a) { return __tempra_syscall(n, a, 0, 0, 0, 0, 0); }
static inline long __syscall2(long n, long a, long b) { return __tempra_syscall(n, a, b, 0, 0, 0, 0); }
static inline long __syscall3(long n, long a, long b, long c) { return __tempra_syscall(n, a, b, c, 0, 0, 0); }
static inline long __syscall4(long n, long a, long b, long c, long d) { return __tempra_syscall(n, a, b, c, d, 0, 0); }
static inline long __syscall5(long n, long a, long b, long c, long d, long e) { return __tempra_syscall(n, a, b, c, d, e, 0); }
static inline long __syscall6(long n, long a, long b, long c, long d, long e, long f) { return __tempra_syscall(n, a, b, c, d, e, f); }

#define IPC_64 0
