/* Soft-float comparisons for the ARM EABI (__aeabi_fcmp*, __aeabi_dcmp*)
 * on integer compares of the IEEE bit patterns. The generic routines go
 * through a three-way compare plus flag shuffling on every call, and the
 * draw walk compares floats tens of thousands of times a frame. Results
 * match IEEE 754: any NaN compares unordered (false, except fcmpun), and
 * +0 equals -0. No FP instructions. */
#include <stdint.h>

static inline uint32_t f_bits(float x) { uint32_t u; __builtin_memcpy(&u, &x, 4); return u; }
static inline uint64_t d_bits(double x) { uint64_t u; __builtin_memcpy(&u, &x, 8); return u; }

/* Sign-magnitude to an order-preserving two's-complement key; -0 and +0
 * both map to 0. */
static inline int32_t f_key(uint32_t u) { return (int32_t)u < 0 ? (int32_t)(0x80000000u - u) : (int32_t)u; }
static inline int64_t d_key(uint64_t u) {
  return (int64_t)u < 0 ? (int64_t)(0x8000000000000000ull - u) : (int64_t)u;
}
static inline int f_nan(uint32_t u) { return (u & 0x7fffffffu) > 0x7f800000u; }
static inline int d_nan(uint64_t u) { return (u & 0x7fffffffffffffffull) > 0x7ff0000000000000ull; }

int __aeabi_fcmpun(float a, float b) { return f_nan(f_bits(a)) | f_nan(f_bits(b)); }
int __aeabi_fcmpeq(float a, float b) {
  uint32_t x = f_bits(a), y = f_bits(b);
  if (f_nan(x) | f_nan(y)) return 0;
  return x == y || ((x | y) & 0x7fffffffu) == 0;
}
int __aeabi_fcmplt(float a, float b) {
  uint32_t x = f_bits(a), y = f_bits(b);
  if (f_nan(x) | f_nan(y)) return 0;
  return f_key(x) < f_key(y);
}
int __aeabi_fcmple(float a, float b) {
  uint32_t x = f_bits(a), y = f_bits(b);
  if (f_nan(x) | f_nan(y)) return 0;
  return f_key(x) <= f_key(y);
}
int __aeabi_fcmpgt(float a, float b) { return __aeabi_fcmplt(b, a); }
int __aeabi_fcmpge(float a, float b) { return __aeabi_fcmple(b, a); }

int __aeabi_dcmpun(double a, double b) { return d_nan(d_bits(a)) | d_nan(d_bits(b)); }
int __aeabi_dcmpeq(double a, double b) {
  uint64_t x = d_bits(a), y = d_bits(b);
  if (d_nan(x) | d_nan(y)) return 0;
  return x == y || ((x | y) & 0x7fffffffffffffffull) == 0;
}
int __aeabi_dcmplt(double a, double b) {
  uint64_t x = d_bits(a), y = d_bits(b);
  if (d_nan(x) | d_nan(y)) return 0;
  return d_key(x) < d_key(y);
}
int __aeabi_dcmple(double a, double b) {
  uint64_t x = d_bits(a), y = d_bits(b);
  if (d_nan(x) | d_nan(y)) return 0;
  return d_key(x) <= d_key(y);
}
int __aeabi_dcmpgt(double a, double b) { return __aeabi_dcmplt(b, a); }
int __aeabi_dcmpge(double a, double b) { return __aeabi_dcmple(b, a); }
