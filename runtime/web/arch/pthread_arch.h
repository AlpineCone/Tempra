extern unsigned char __tempra_thread[];
static inline unsigned long __get_tp(void) { return (unsigned long)__tempra_thread; }

#define MC_PC pc
