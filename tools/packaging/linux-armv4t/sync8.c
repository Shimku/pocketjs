/* Single-thread stand-ins for the 8-byte __sync_* builtins. ARMv4T has no
 * LDREX or STREX, so the compiler runtime provides no 64-bit atomics. QuickJS
 * references them for Atomics on BigInt arrays, which no PocketJS code runs.
 * The asm labels give each function the builtin's symbol without redeclaring
 * the builtin. */
#include <stdint.h>

#define OP(label, id, expr)                                         \
  uint64_t id(uint64_t *p, uint64_t v) __asm__(label);              \
  uint64_t id(uint64_t *p, uint64_t v) {                            \
    uint64_t old = *p;                                              \
    *p = (expr);                                                    \
    return old;                                                     \
  }
OP("__sync_fetch_and_add_8", fetch_add, old + v)
OP("__sync_fetch_and_sub_8", fetch_sub, old - v)
OP("__sync_fetch_and_and_8", fetch_and, old & v)
OP("__sync_fetch_and_or_8", fetch_or, old | v)
OP("__sync_fetch_and_xor_8", fetch_xor, old ^ v)
OP("__sync_lock_test_and_set_8", test_and_set, v)

uint64_t compare_and_swap(uint64_t *p, uint64_t expected, uint64_t desired) __asm__("__sync_val_compare_and_swap_8");
uint64_t compare_and_swap(uint64_t *p, uint64_t expected, uint64_t desired) {
  uint64_t old = *p;
  if (old == expected) *p = desired;
  return old;
}
