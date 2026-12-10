/* src/softfloat.c against the host's own arithmetic, bit for bit (NaNs: both NaN is enough).
** The soft-float functions are built here as sf_adddf3 and so on, so the host's operators stay real. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

double sf_adddf3(double, double); double sf_subdf3(double, double); double sf_muldf3(double, double);
double sf_divdf3(double, double); double sf_negdf2(double);
int sf_eqdf2(double, double), sf_nedf2(double, double), sf_ltdf2(double, double), sf_ledf2(double, double);
int sf_gtdf2(double, double), sf_gedf2(double, double), sf_unorddf2(double, double);
double sf_floatsidf(int), sf_floatunsidf(unsigned), sf_floatdidf(long long), sf_floatundidf(unsigned long long);
int sf_fixdfsi(double); unsigned sf_fixunsdfsi(double); long long sf_fixdfdi(double); unsigned long long sf_fixunsdfdi(double);
double sf_extendsfdf2(float);

static uint64_t bits(double d){ uint64_t u; memcpy(&u, &d, 8); return u; }
static double dbl(uint64_t u){ double d; memcpy(&d, &u, 8); return d; }
static uint64_t rng = 88172645463325252ULL;
static uint64_t rnd(void){ rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

static long long fails, checks;
static void bad(const char *op, double a, double b, double got, double want)
{
  if( fails++ < 20 )
    printf("FAIL %s(%a, %a) = %a (%016llx), want %a (%016llx)\n", op, a, b, got, (unsigned long long)bits(got), want, (unsigned long long)bits(want));
}
static int same(double got, double want){ return bits(got)==bits(want) || (isnan(got) && isnan(want)); }
#define CHK(op, got, want, a, b) do{ checks++; if(!same((got),(want))) bad(op, a, b, got, want); }while(0)
#define CHKI(op, got, want, a, b) do{ checks++; if((got)!=(want)){ if(fails++<20) printf("FAIL %s(%a, %a) = %lld want %lld\n", op, (double)(a), (double)(b), (long long)(got), (long long)(want)); } }while(0)

/* a different sign convention for comparisons: only the truth of each relation matters */
static void cmp(double a, double b)
{
  CHKI("eq", sf_eqdf2(a,b)==0, a==b, a, b);
  CHKI("ne", sf_nedf2(a,b)!=0, a!=b, a, b);
  CHKI("lt", sf_ltdf2(a,b)<0, a<b, a, b);
  CHKI("le", sf_ledf2(a,b)<=0, a<=b, a, b);
  CHKI("gt", sf_gtdf2(a,b)>0, a>b, a, b);
  CHKI("ge", sf_gedf2(a,b)>=0, a>=b, a, b);
  CHKI("unord", sf_unorddf2(a,b)!=0, isnan(a)||isnan(b), a, b);
}

static void both(double a, double b)
{
  CHK("add", sf_adddf3(a,b), a+b, a, b);
  CHK("sub", sf_subdf3(a,b), a-b, a, b);
  CHK("mul", sf_muldf3(a,b), a*b, a, b);
  CHK("div", sf_divdf3(a,b), a/b, a, b);
  cmp(a, b);
}

static double pick(void)   /* random doubles that reach the interesting places */
{
  uint64_t r = rnd();
  switch( r & 15 ){
    case 0: return dbl(rnd());                                          /* anything */
    case 1: return dbl(rnd() & 0x800FFFFFFFFFFFFFULL);                 /* subnormal */
    case 2: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | 0x0010000000000000ULL); /* near the smallest normal */
    case 3: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | 0x7FE0000000000000ULL); /* near the largest */
    case 4: return (double)(int64_t)rnd();                              /* integers */
    case 5: return (double)(int32_t)rnd() / 1000.0;
    case 6: return dbl((rnd() & 0x800FFFFFFFFFFFFFULL) | ((uint64_t)(1023 + (int)(rnd() % 7) - 3) << 52)); /* near one */
    case 7: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(1023 + (int)(rnd() % 120) - 60) << 52) | (rnd() & 0xFF)); /* few bits set */
    case 8: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(rnd() % 2047) << 52) | (rnd() & 0xFFFFFFFFFFFFFULL)); /* any exponent */
    default: return dbl((rnd() & 0x8000000000000000ULL) | ((uint64_t)(1023 + (int)(rnd() % 80) - 40) << 52) | (rnd() & 0xFFFFFFFFFFFFFULL));
  }
}

int main(void)
{
  static const uint64_t special[] = {
    0x0000000000000000ULL, 0x8000000000000000ULL, 0x0000000000000001ULL, 0x8000000000000001ULL, 0x000FFFFFFFFFFFFFULL,
    0x0010000000000000ULL, 0x8010000000000000ULL, 0x0010000000000001ULL, 0x3FF0000000000000ULL, 0xBFF0000000000000ULL,
    0x3FF0000000000001ULL, 0x3FEFFFFFFFFFFFFFULL, 0x3FF8000000000000ULL, 0x4000000000000000ULL, 0x4008000000000000ULL,
    0x7FEFFFFFFFFFFFFFULL, 0xFFEFFFFFFFFFFFFFULL, 0x7FF0000000000000ULL, 0xFFF0000000000000ULL, 0x7FF8000000000000ULL,
    0x7FF0000000000001ULL, 0xFFF8000000000000ULL, 0x3FB999999999999AULL, 0x4059000000000000ULL, 0x433FFFFFFFFFFFFFULL,
    0x4340000000000000ULL, 0x4340000000000001ULL, 0x3CA0000000000000ULL, 0x7FE0000000000000ULL, 0x0360000000000000ULL,
  };
  const int ns = sizeof(special)/sizeof(special[0]);
#ifndef N_ITER
#define N_ITER 20000000
#endif
  long long i, n = N_ITER;
  int x, y;

  for(x=0; x<ns; x++) for(y=0; y<ns; y++) both(dbl(special[x]), dbl(special[y]));
  for(x=0; x<ns; x++){ double a = dbl(special[x]); CHK("neg", sf_negdf2(a), -a, a, 0); }
  for(i=0; i<n; i++){
    double a = pick(), b = pick();
    both(a, b);
    if( (i & 3)==0 ){                          /* the same exponent or one apart: cancellation, ties */
      uint64_t ua = bits(a), ub = (ua & 0xFFF0000000000000ULL) ^ (rnd() & 0x800FFFFFFFFFFFFFULL);
      both(a, dbl(ub));
      both(a, dbl(ua ^ (rnd() & 0xFFULL)));
      both(a, -a);
    }
  }
  /* conversions */
  {
    static const long long iv[] = { 0, 1, -1, 2147483647LL, -2147483648LL, 4294967295LL, 9007199254740992LL, 9007199254740993LL,
      9007199254740995LL, 9223372036854775807LL, (-9223372036854775807LL-1), 9223372036854774784LL, 9223372036854775295LL, 4611686018427387905LL };
    for(x=0; x<(int)(sizeof(iv)/sizeof(iv[0])); x++){
      long long v = iv[x];
      CHK("floatdidf", sf_floatdidf(v), (double)v, (double)v, 0);
      CHK("floatundidf", sf_floatundidf((unsigned long long)v), (double)(unsigned long long)v, (double)v, 0);
      CHK("floatsidf", sf_floatsidf((int)v), (double)(int)v, (double)v, 0);
      CHK("floatunsidf", sf_floatunsidf((unsigned)v), (double)(unsigned)v, (double)v, 0);
    }
    for(i=0; i<n; i++){
      uint64_t r = rnd();
      int sh = (int)(rnd() % 64);
      long long v = (long long)(r >> sh) * ((rnd() & 1) ? -1 : 1);
      unsigned long long u = r >> sh;
      CHK("floatdidf", sf_floatdidf(v), (double)v, (double)v, 0);
      CHK("floatundidf", sf_floatundidf(u), (double)u, (double)u, 0);
      CHK("floatsidf", sf_floatsidf((int)v), (double)(int)v, (double)v, 0);
      CHK("floatunsidf", sf_floatunsidf((unsigned)u), (double)(unsigned)u, (double)u, 0);
      {
        double d = pick();
        if( !isnan(d) ){
          if( d > -2147483649.0 && d < 2147483648.0 ) CHKI("fixdfsi", sf_fixdfsi(d), (int)d, d, 0);
          if( d > -1.0 && d < 4294967296.0 ) CHKI("fixunsdfsi", (long long)sf_fixunsdfsi(d), (long long)(unsigned)d, d, 0);
          if( d >= -9223372036854775808.0 && d < 9223372036854775808.0 ) CHKI("fixdfdi", sf_fixdfdi(d), (long long)d, d, 0);
          if( d > -1.0 && d < 18446744073709551616.0 ) CHKI("fixunsdfdi", (long long)sf_fixunsdfdi(d), (long long)(unsigned long long)d, d, 0);
        }
        /* out of range and NaN: saturate (the C result is undefined) */
        CHKI("fixdfsi sat+", sf_fixdfsi(1e300), 2147483647, 1e300, 0);
        CHKI("fixdfsi sat-", sf_fixdfsi(-1e300), -2147483647-1, -1e300, 0);
        CHKI("fixdfdi sat+", sf_fixdfdi(INFINITY), 9223372036854775807LL, 0, 0);
        CHKI("fixdfdi sat-", sf_fixdfdi(-INFINITY), (-9223372036854775807LL-1), 0, 0);
        CHKI("fixdfsi nan", sf_fixdfsi(NAN), 0, 0, 0);
        CHKI("fixunsdfsi neg", (long long)sf_fixunsdfsi(-5.0), 0, -5.0, 0);
      }
      {
        uint32_t fb = (uint32_t)rnd(); float f; memcpy(&f, &fb, 4);
        CHK("extendsfdf2", sf_extendsfdf2(f), (double)f, (double)f, 0);
      }
    }
    for(i=0; i<4000000; i++){                  /* every float with a small exponent: subnormals included */
      uint32_t fb = (uint32_t)(rnd() & 0x807FFFFFu) | ((uint32_t)(rnd() % 3) << 23); float f; memcpy(&f, &fb, 4);
      CHK("extendsfdf2 sub", sf_extendsfdf2(f), (double)f, (double)f, 0);
    }
  }
  printf("softfloat: %lld checks, %lld failures\n", checks, fails);
  return fails != 0;
}
