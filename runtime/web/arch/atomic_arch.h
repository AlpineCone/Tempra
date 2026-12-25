#define a_cas a_cas
static inline int a_cas(volatile int* p, int t, int s) { return __sync_val_compare_and_swap(p, t, s); }

#define a_cas_p a_cas_p
static inline void* a_cas_p(volatile void* p, void* t, void* s) { return (void*)__sync_val_compare_and_swap((volatile long*)p, (long)t, (long)s); }

#define a_barrier a_barrier
static inline void a_barrier(void) { __sync_synchronize(); }

#define a_crash a_crash
static inline void a_crash(void) { __builtin_trap(); }

#define a_ctz_64 a_ctz_64
static inline int a_ctz_64(unsigned long long x) { return __builtin_ctzll(x); }

#define a_clz_64 a_clz_64
static inline int a_clz_64(unsigned long long x) { return __builtin_clzll(x); }
