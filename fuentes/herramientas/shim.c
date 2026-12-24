// Funciones que normalmente pone el compilador de Microsoft (MSVC) y que la
// libreria vhfkm.lib espera encontrar. Las damos nosotros para compilar con clang.
long _InterlockedCompareExchange(long volatile *d, long e, long c)
{ __atomic_compare_exchange_n(d, &c, e, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST); return c; }
long _InterlockedDecrement(long volatile *d) { return __atomic_sub_fetch(d, 1, __ATOMIC_SEQ_CST); }
long _InterlockedExchange(long volatile *d, long v) { return __atomic_exchange_n(d, v, __ATOMIC_SEQ_CST); }
int __GSHandlerCheck(void *a, void *b, void *c, void *d) { return 1; /* ExceptionContinueSearch */ }
__asm__(
  ".globl __security_push_cookie\n__security_push_cookie:\n  sub sp, sp, #16\n  ret\n"
  ".globl __security_pop_cookie\n__security_pop_cookie:\n  add sp, sp, #16\n  ret\n");
