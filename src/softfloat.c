/* IEEE 754 binary64 arithmetic for a library that cannot count on mathieeedoubbas.library.
**
** GCC with -msoft-float turns every double operation into a call to one of the functions below
** (libgcc's names), and the toolchain's C library answers them with calls into the system's
** mathieeedoubbas.library, which has to be opened first and which has no infinity or NaN: it
** saturates. SQLite does ordinary arithmetic and comparisons on doubles, formats them and parses
** them, and with the system library a float that overflows gives a different answer than on any
** other machine. These give the same answer as an IEEE machine, bit for bit (test/softfloat_test.c
** checks that against the host's own arithmetic), round to nearest even, with subnormals, infinities
** and NaNs, and need nothing from the system.
**
** Not here: the transcendental functions (SQLite's math functions are not built in), and float
** to double or back beyond what SQLite uses.
**
** The code uses integers only. It must never use a double operation itself, or it would call itself.
**
** Written for this project, not taken from another implementation. MIT licence (see LICENSE).
*/
#include <string.h>

#ifndef SF_PREFIX
#define SF_PREFIX __
#endif
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define SF(name) CAT(SF_PREFIX, name)

typedef unsigned int u32;
typedef int s32;
typedef unsigned long long u64;
typedef long long s64;

static u64 bits_of(double d){ u64 u; memcpy(&u, &d, 8); return u; }
static double dbl_of(u64 u){ double d; memcpy(&d, &u, 8); return d; }

#define SIGN_BIT   0x8000000000000000ULL
#define EXP_MASK   0x7FF0000000000000ULL
#define FRAC_MASK  0x000FFFFFFFFFFFFFULL
#define QNAN       0x7FF8000000000000ULL
#define HIDDEN     0x0010000000000000ULL

/* 64-bit values are handled as two 32-bit halves wherever the shift or multiplication is variable:
** the compiler turns those into calls to libgcc (one for every shift), which costs far more than
** the work. A 32-bit shift by a register and bfffo (for clz) are single instructions on a 68020. */
#define HI(x) ((u32)((x) >> 32))
#define LO(x) ((u32)(x))
#define MK(hi, lo) (((u64)(u32)(hi) << 32) | (u32)(lo))

static int clz32(u32 x){ return x ? __builtin_clz(x) : 32; }
static int clz64(u64 x){ return HI(x) ? clz32(HI(x)) : 32 + clz32(LO(x)); }

static u64 shl64(u64 x, int n)         /* 0 <= n <= 63 */
{
  u32 hi = HI(x), lo = LO(x);
  if( n >= 32 ){ hi = lo << (n - 32); lo = 0; }
  else if( n ){ hi = (hi << n) | (lo >> (32 - n)); lo <<= n; }
  return MK(hi, lo);
}

static u64 shr64(u64 x, int n)         /* 0 <= n <= 63 */
{
  u32 hi = HI(x), lo = LO(x);
  if( n >= 32 ){ lo = hi >> (n - 32); hi = 0; }
  else if( n ){ lo = (lo >> n) | (hi << (32 - n)); hi >>= n; }
  return MK(hi, lo);
}

/* Shift right, keeping anything shifted out as a sticky bit in bit 0. */
static u64 shr_jam(u64 x, int n)
{
  if( n==0 ) return x;
  if( n<64 ) return shr64(x, n) | (shl64(x, 64 - n) != 0);   /* n==... 64-n is 1..63 */
  return x != 0;
}

static int is_nan(u64 u){ return (u & EXP_MASK)==EXP_MASK && (u & FRAC_MASK)!=0; }
static int is_inf(u64 u){ return (u & ~SIGN_BIT)==EXP_MASK; }
static int is_zero(u64 u){ return (u & ~SIGN_BIT)==0; }

/* A finite value taken apart: value = (sig / 2^62) * 2^(be - 1023), with sig's top bit at bit 62
** (or sig 0 for zero). Subnormals are normalised, so be can be below 1. */
static void unpack(u64 u, int *be, u64 *sig)
{
  u64 frac = u & FRAC_MASK;
  int e = (int)((u >> 52) & 0x7FF);
  if( e ){
    *be = e;
    *sig = (frac | HIDDEN) << 10;
  }else if( frac ){
    int sh = clz64(frac) - 1;              /* bring the top bit to bit 62 */
    *sig = shl64(frac, sh);
    *be = 1 - (sh - 10);                   /* a subnormal is frac * 2^-1074; 10 for the 10 low bits of sig */
  }else{
    *be = 0;
    *sig = 0;
  }
}

/* Round and pack. sig has its top bit at bit 62; the 10 low bits are rounding bits, and bit 0 also
** stands for anything lost below it. Rounds to nearest, ties to even. */
static u64 round_pack(int sign, int be, u64 sig)
{
  u64 s = sign ? SIGN_BIT : 0, rb, m;
  int sub = 0;
  if( be > 0x7FE ) return s | EXP_MASK;
  if( be <= 0 ){
    sig = shr_jam(sig, 1 - be);
    sub = 1;
  }
  rb = sig & 0x3FF;
  m = (sig + 0x200) >> 10;                 /* may carry out to bit 53 */
  if( rb==0x200 ) m &= ~1ULL;              /* exactly half: to even */
  if( sub ) return s | m;                  /* m==HIDDEN is the smallest normal, and packs as such */
  return s | (((u64)(be - 1) << 52) + m);  /* the hidden bit of m supplies the final +1; a carry makes infinity */
}

/* ---- add, subtract ---------------------------------------------------------------------- */

static u64 add_bits(u64 a, u64 b)
{
  int sa = (int)(a >> 63), sb = (int)(b >> 63);
  int ea, eb, be;
  u64 ma, mb, r;
  if( is_nan(a) || is_nan(b) ) return QNAN;
  if( is_inf(a) ){
    if( is_inf(b) && sa!=sb ) return QNAN;     /* inf - inf */
    return a;
  }
  if( is_inf(b) ) return b;
  if( is_zero(a) ){
    if( is_zero(b) ) return (sa && sb) ? SIGN_BIT : 0;   /* -0 + -0 is -0, anything else +0 */
    return b;
  }
  if( is_zero(b) ) return a;
  unpack(a, &ea, &ma);
  unpack(b, &eb, &mb);
  if( ea < eb ){ int t = ea; ea = eb; eb = t; u64 u = ma; ma = mb; mb = u; t = sa; sa = sb; sb = t; }
  mb = shr_jam(mb, ea - eb);
  be = ea;
  if( sa==sb ){
    r = ma + mb;                               /* below 2^64: both are below 2^63 */
    if( r >> 63 ){ r = shr_jam(r, 1); be++; }
    return round_pack(sa, be, r);
  }
  if( ma==mb ) return 0;                       /* exact cancellation is +0 */
  if( ma < mb ){ u64 u = ma; ma = mb; mb = u; sa = sb; }
  r = ma - mb;
  {
    int sh = clz64(r) - 1;                     /* back to bit 62 */
    r = shl64(r, sh);
    be -= sh;
  }
  return round_pack(sa, be, r);
}

double SF(adddf3)(double a, double b){ return dbl_of(add_bits(bits_of(a), bits_of(b))); }
double SF(subdf3)(double a, double b){ return dbl_of(add_bits(bits_of(a), bits_of(b) ^ SIGN_BIT)); }
double SF(negdf2)(double a){ return dbl_of(bits_of(a) ^ SIGN_BIT); }

/* ---- multiply --------------------------------------------------------------------------- */

/* 32 x 32 -> 64 from four 16 x 16 products. A 68020 has mulu.l for this, but the 68060 does not (it is
** emulated, if the support package is installed), and gcc for the 68020-60 will not use it: it calls
** libgcc's __muldi3 instead, which is slower than this. */
static u64 mul32(u32 a, u32 b)
{
  u32 a0 = a & 0xFFFF, a1 = a >> 16, b0 = b & 0xFFFF, b1 = b >> 16;
  u32 p00 = a0*b0, p01 = a0*b1, p10 = a1*b0, p11 = a1*b1;
  u32 mid = (p00 >> 16) + (p01 & 0xFFFF) + (p10 & 0xFFFF);
  return MK(p11 + (p01 >> 16) + (p10 >> 16) + (mid >> 16), (mid << 16) | (p00 & 0xFFFF));
}

/* 64 x 64 -> 128 */
static void mul64(u64 a, u64 b, u64 *hi, u64 *lo)
{
  u32 a0 = LO(a), a1 = HI(a), b0 = LO(b), b1 = HI(b);
  u64 p00 = mul32(a0, b0), p01 = mul32(a0, b1), p10 = mul32(a1, b0), p11 = mul32(a1, b1);
  u64 mid = (u64)HI(p00) + LO(p01) + LO(p10);     /* the middle column, with its carries (up to 34 bits) */
  *lo = MK(LO(mid), LO(p00));
  *hi = p11 + HI(p01) + HI(p10) + HI(mid);
}

static u64 mul_bits(u64 a, u64 b)
{
  int sign = (int)((a ^ b) >> 63);
  int ea, eb, be;
  u64 ma, mb, hi, lo, sig;
  if( is_nan(a) || is_nan(b) ) return QNAN;
  if( is_inf(a) || is_inf(b) ){
    if( is_zero(a) || is_zero(b) ) return QNAN;        /* inf * 0 */
    return (sign ? SIGN_BIT : 0) | EXP_MASK;
  }
  if( is_zero(a) || is_zero(b) ) return sign ? SIGN_BIT : 0;
  unpack(a, &ea, &ma);
  unpack(b, &eb, &mb);
  /* the 53-bit mantissas, as 64-bit numbers with the top bit set, multiplied exactly */
  mul64(ma << 1, mb, &hi, &lo);
  /* ma and mb are the mantissas times 2^10, top bit at 62. ma<<1 and mb have tops at 63 and 62, so the
  ** product's high word has its top at 62 or 61: it is the result's significand with sticky below. */
  be = ea + eb - 1023;
  if( !(hi >> 62) ){                                   /* top at 61: one more bit from below */
    hi = (hi << 1) | (lo >> 63);
    lo <<= 1;
    be--;
  }
  sig = hi | (lo != 0);
  return round_pack(sign, be + 1, sig);
}

double SF(muldf3)(double a, double b){ return dbl_of(mul_bits(bits_of(a), bits_of(b))); }

/* ---- divide ----------------------------------------------------------------------------- */

static u64 div_bits(u64 a, u64 b)
{
  int sign = (int)((a ^ b) >> 63);
  int ea, eb, be, i;
  u64 ma, mb, q = 0, rem;
  if( is_nan(a) || is_nan(b) ) return QNAN;
  if( is_inf(a) ){
    if( is_inf(b) ) return QNAN;
    return (sign ? SIGN_BIT : 0) | EXP_MASK;
  }
  if( is_inf(b) ) return sign ? SIGN_BIT : 0;
  if( is_zero(b) ){
    if( is_zero(a) ) return QNAN;                      /* 0/0 */
    return (sign ? SIGN_BIT : 0) | EXP_MASK;           /* x/0 */
  }
  if( is_zero(a) ) return sign ? SIGN_BIT : 0;
  unpack(a, &ea, &ma);
  unpack(b, &eb, &mb);
  ma >>= 10; mb >>= 10;                                /* the 53-bit mantissas, top bit at 52 */
  be = ea - eb + 1023;
  if( ma < mb ){ ma <<= 1; be--; }                     /* now mb <= ma < 2*mb: the quotient is in [1, 2) */
  rem = ma;
  for(i=0; i<63; i++){                                 /* 63 quotient bits: the top at bit 62 */
    q <<= 1;
    if( rem >= mb ){ rem -= mb; q |= 1; }
    rem <<= 1;
  }
  q |= (rem != 0);                                     /* sticky */
  return round_pack(sign, be, q);
}

double SF(divdf3)(double a, double b){ return dbl_of(div_bits(bits_of(a), bits_of(b))); }

/* ---- comparisons ------------------------------------------------------------------------ */
/* libgcc's conventions: each returns a value to be compared with 0 using the operator in its name;
** unordered (a NaN) makes the answer false, so the value is chosen to say so. */

static int cmp_bits(u64 a, u64 b)   /* -1, 0, 1 for two numbers that are not NaN */
{
  if( is_zero(a) && is_zero(b) ) return 0;
  if( (a >> 63) != (b >> 63) ) return (a >> 63) ? -1 : 1;
  if( a==b ) return 0;
  return ((a < b) != (int)(a >> 63)) ? -1 : 1;         /* negative numbers order the other way */
}

#define CMP(name, unordered)                                           \
  int SF(name)(double a, double b)                                     \
  {                                                                    \
    u64 x = bits_of(a), y = bits_of(b);                                \
    if( is_nan(x) || is_nan(y) ) return unordered;                     \
    return cmp_bits(x, y);                                             \
  }
CMP(eqdf2, 1)
CMP(nedf2, 1)
CMP(ltdf2, 1)
CMP(ledf2, 1)
CMP(gtdf2, -1)
CMP(gedf2, -1)

int SF(unorddf2)(double a, double b){ return is_nan(bits_of(a)) || is_nan(bits_of(b)); }

/* ---- integer to double ------------------------------------------------------------------ */

static u64 from_mag(int sign, u64 mag)    /* an unsigned magnitude of up to 64 bits */
{
  int L;
  u64 sig;
  if( !mag ) return 0;
  L = 63 - clz64(mag);                    /* position of the top bit */
  sig = L > 62 ? shr_jam(mag, L - 62) : shl64(mag, 62 - L);
  return round_pack(sign, 1023 + L, sig);
}

double SF(floatsidf)(s32 i){ return dbl_of(from_mag(i < 0, i < 0 ? (u64)(-(s64)i) : (u64)i)); }
double SF(floatunsidf)(u32 i){ return dbl_of(from_mag(0, i)); }
double SF(floatdidf)(s64 i){ return dbl_of(from_mag(i < 0, i < 0 ? (u64)0 - (u64)i : (u64)i)); }
double SF(floatundidf)(u64 i){ return dbl_of(from_mag(0, i)); }

/* ---- double to integer: toward zero, saturating, NaN as 0 ------------------------------- */

/* The truncated magnitude as a 64-bit value; *over says it did not fit in 64 bits. */
static u64 to_mag(u64 u, int *over)
{
  int e = (int)((u >> 52) & 0x7FF) - 1023;
  u64 m = (u & FRAC_MASK) | HIDDEN;
  *over = 0;
  if( e < 0 ) return 0;                   /* below one, subnormals included */
  if( e > 63 ){ *over = 1; return 0; }
  if( e >= 52 ) return shl64(m, e - 52);
  return shr64(m, 52 - e);
}

static s64 to_signed(u64 u, u64 limit)    /* limit: the largest positive magnitude */
{
  int over, neg = (int)(u >> 63);
  u64 mag;
  if( is_nan(u) ) return 0;
  mag = to_mag(u, &over);
  if( is_inf(u) ) over = 1;
  if( neg ){
    if( over || mag > limit + 1 ) return (s64)(0 - (limit + 1));
    return (s64)(0 - mag);
  }
  if( over || mag > limit ) return (s64)limit;
  return (s64)mag;
}

s32 SF(fixdfsi)(double d){ return (s32)to_signed(bits_of(d), 0x7FFFFFFFULL); }
s64 SF(fixdfdi)(double d){ return to_signed(bits_of(d), 0x7FFFFFFFFFFFFFFFULL); }

static u64 to_unsigned(u64 u, u64 limit)
{
  int over;
  u64 mag;
  if( is_nan(u) || (u >> 63) ) return 0;                 /* negative: zero (unsigned conversion of a negative is undefined in C) */
  mag = to_mag(u, &over);
  if( is_inf(u) || over || mag > limit ) return limit;
  return mag;
}

u32 SF(fixunsdfsi)(double d){ return (u32)to_unsigned(bits_of(d), 0xFFFFFFFFULL); }
u64 SF(fixunsdfdi)(double d){ return to_unsigned(bits_of(d), 0xFFFFFFFFFFFFFFFFULL); }

/* ---- float to double -------------------------------------------------------------------- */

double SF(extendsfdf2)(float f)
{
  u32 u;
  u64 s, frac;
  int e;
  memcpy(&u, &f, 4);
  s = (u64)(u >> 31) << 63;
  e = (int)((u >> 23) & 0xFF);
  frac = u & 0x7FFFFF;
  if( e==0xFF ) return dbl_of(s | EXP_MASK | (frac << 29) | (frac ? 0x0008000000000000ULL : 0));  /* inf, or a quiet NaN */
  if( e==0 ){
    if( !frac ) return dbl_of(s);
    {                                       /* a subnormal float (frac * 2^-149) is a normal double */
      int top = 63 - clz64(frac);           /* position of its top bit */
      frac = shl64(frac, 52 - top) & FRAC_MASK;
      return dbl_of(s | ((u64)(1023 + top - 149) << 52) | frac);
    }
  }
  return dbl_of(s | ((u64)(e - 127 + 1023) << 52) | (frac << 29));
}
