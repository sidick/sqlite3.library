/* Host: write test vectors for the 68k build of src/softfloat.c, with the host's hardware results.
** The 68k program test/softfloat_68k.c checks the shipped object (-O3, bfffo, 68060-safe code) against them,
** which the host build of the same source in test/softfloat_test.c does not cover. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

static uint64_t rng = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd(void){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }
static double dbl(uint64_t u){ double d; memcpy(&d, &u, 8); return d; }
static uint64_t bits(double d){ uint64_t u; memcpy(&u, &d, 8); return u; }

static double pick(void)
{
  uint64_t r = rnd();
  switch( r & 15 ){
    case 0: return dbl(rnd());
    case 1: return dbl(rnd() & 0x800FFFFFFFFFFFFFULL);
    case 2: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | 0x0010000000000000ULL);
    case 3: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | 0x7FE0000000000000ULL);
    case 4: return (double)(int64_t)rnd();
    case 5: return (double)(int32_t)rnd() / 1000.0;
    case 6: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | ((uint64_t)(1023 + (int)(rnd() % 7) - 3) << 52));
    case 7: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(1023 + (int)(rnd() % 120) - 60) << 52) | (rnd() & 0xFF));
    case 8: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(rnd() % 2047) << 52) | (rnd() & 0xFFFFFFFFFFFFFULL));
    default: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(1023 + (int)(rnd() % 80) - 40) << 52) | (rnd() & 0xFFFFFFFFFFFFFULL));
  }
}

/* big-endian, so the 68k reads it directly */
static void put32(FILE *f, uint32_t v){ fputc(v >> 24, f); fputc(v >> 16, f); fputc(v >> 8, f); fputc(v, f); }
static void rec(FILE *f, uint32_t op, uint64_t a, uint64_t b, uint64_t r)
{
  put32(f, op); put32(f, (uint32_t)(a >> 32)); put32(f, (uint32_t)a); put32(f, (uint32_t)(b >> 32)); put32(f, (uint32_t)b);
  put32(f, (uint32_t)(r >> 32)); put32(f, (uint32_t)r);
}
/* relations as bits: eq, ne, lt, le, gt, ge, unordered */
static uint32_t rel(double a, double b)
{
  return (a==b) | (a!=b)<<1 | (a<b)<<2 | (a<=b)<<3 | (a>b)<<4 | (a>=b)<<5 | (isnan(a)||isnan(b))<<6;
}

int main(int argc, char **argv)
{
  FILE *f = fopen(argc > 1 ? argv[1] : "softfloat.vec", "wb");
  long i, n = argc > 2 ? atol(argv[2]) : 300000;
  if( !f ){ perror("softfloat_golden: cannot create the vector file"); return 1; }
  {  /* the exact edges of the integer conversions, and around them */
    static const double edge[] = { 0.0, -0.0, 0.5, -0.5, 0.99999999999999989, -0.99999999999999989, 1.0, -1.0, 1.5, -1.5,
      2147483647.0, 2147483647.5, 2147483647.9999998, 2147483648.0, -2147483647.5, -2147483648.0, -2147483648.5, -2147483649.0,
      4294967295.0, 4294967295.5, 4294967296.0, 9007199254740992.0, 9223372036854774784.0, 9223372036854775807.0,
      9223372036854775808.0, -9223372036854775808.0, -9223372036854777856.0, 18446744073709549568.0, 18446744073709551615.0,
      18446744073709551616.0, 1e300, -1e300, INFINITY, -INFINITY, NAN, -NAN, 4.9e-324, -4.9e-324 };
    unsigned k;
    for(k=0; k<sizeof(edge)/sizeof(edge[0]); k++){
      double a = edge[k];
      int64_t i64 = isnan(a) ? 0 : a >= 9223372036854775808.0 ? INT64_MAX : a < -9223372036854775808.0 ? INT64_MIN : (int64_t)a;
      uint64_t u64v = isnan(a) ? 0 : a >= 18446744073709551616.0 ? UINT64_MAX : a < 0 ? 0 : (uint64_t)a;
      int32_t i32 = isnan(a) ? 0 : a >= 2147483648.0 ? INT32_MAX : a <= -2147483649.0 ? INT32_MIN : (int32_t)a;
      rec(f, 9, bits(a), 0, (uint32_t)i32);
      rec(f, 7, bits(a), 0, (uint64_t)i64);
      rec(f, 8, bits(a), 0, u64v);
    }
  }
  for(i=0; i<n; i++){
    double a = pick(), b = pick();
    if( i % 4==0 ){ uint64_t ua = bits(a); b = dbl((ua & 0xFFF0000000000000ULL) ^ (rnd() & 0x800FFFFFFFFFFFFFULL)); }
    rec(f, 0, bits(a), bits(b), bits(a + b));
    rec(f, 1, bits(a), bits(b), bits(a - b));
    rec(f, 2, bits(a), bits(b), bits(a * b));
    rec(f, 3, bits(a), bits(b), bits(a / b));
    rec(f, 4, bits(a), bits(b), rel(a, b));
    {
      int64_t v = (int64_t)(rnd() >> (rnd() % 64)) * ((rnd() & 1) ? -1 : 1);
      uint64_t u = rnd() >> (rnd() % 64);
      rec(f, 5, (uint64_t)v, 0, bits((double)v));
      rec(f, 6, u, 0, bits((double)u));
      rec(f, 11, (uint64_t)(uint32_t)(int32_t)v, 0, bits((double)(int32_t)v));
      /* To integers: truncate, saturate, NaN as 0, negative to unsigned as 0. Written out here, not taken from the
      ** host's casts, which are undefined for exactly the values that matter. */
      {
        int64_t i64; uint64_t u64v; int32_t i32;
        if( isnan(a) ){ i64 = 0; u64v = 0; i32 = 0; }
        else{
          i64 = a >= 9223372036854775808.0 ? INT64_MAX : a < -9223372036854775808.0 ? INT64_MIN : (int64_t)a;
          u64v = a >= 18446744073709551616.0 ? UINT64_MAX : a < 0 ? 0 : (uint64_t)a;
          i32 = a >= 2147483648.0 ? INT32_MAX : a <= -2147483649.0 ? INT32_MIN : (int32_t)a;
        }
        rec(f, 9, bits(a), 0, (uint32_t)i32);
        rec(f, 7, bits(a), 0, (uint64_t)i64);
        rec(f, 8, bits(a), 0, u64v);
      }
      { uint32_t fb = (uint32_t)rnd(); float fl; memcpy(&fl, &fb, 4); rec(f, 10, fb, 0, bits((double)fl)); }
    }
  }
  if( fclose(f)!=0 ){ perror("softfloat_golden: writing the vector file"); return 1; }
  return 0;
}
