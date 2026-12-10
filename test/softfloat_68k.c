/* The shipped soft-float object, on the 68k, against the host's hardware results (test/softfloat_golden.c).
**     softfloat_68k VECTORFILE
** Every result must match bit for bit (a NaN need only be a NaN). Uses plain C operators on doubles, which
** the compiler turns into calls to the functions in src/softfloat.c. */
#include <stdio.h>
#include <string.h>

typedef unsigned int u32;
typedef unsigned long long u64;
typedef long long s64;

static u64 bits(double d){ u64 u; memcpy(&u, &d, 8); return u; }
static double dbl(u64 u){ double d; memcpy(&d, &u, 8); return d; }
static int isnan_bits(u64 u){ return ((u >> 52) & 0x7FF)==0x7FF && (u & 0xFFFFFFFFFFFFFULL); }
static u64 get64(const u32 *p){ return ((u64)p[0] << 32) | p[1]; }

int main(int argc, char **argv)
{
  FILE *f;
  u32 r[7];
  long n = 0, bad = 0;
  if( argc < 2 || !(f = fopen(argv[1], "rb")) ){ printf("usage: softfloat_68k VECTORFILE\n"); return 10; }
  size_t got_items;
  while( (got_items = fread(r, 4, 7, f))==7 ){
    u32 op = r[0];
    double a = dbl(get64(r + 1)), b = dbl(get64(r + 3));
    u64 want = get64(r + 5), got = 0;
    int ok;
    switch( op ){
      case 0: got = bits(a + b); break;
      case 1: got = bits(a - b); break;
      case 2: got = bits(a * b); break;
      case 3: got = bits(a / b); break;
      case 4: got = (a==b) | (a!=b)<<1 | (a<b)<<2 | (a<=b)<<3 | (a>b)<<4 | (a>=b)<<5 | (a!=a || b!=b)<<6; break;
      case 5: got = bits((double)(s64)get64(r + 1)); break;
      case 6: got = bits((double)get64(r + 1)); break;
      case 11: got = bits((double)(int)r[2]); break;
      case 7: got = (u64)(s64)a; break;
      case 8: got = (u64)a; break;
      case 9: got = (u32)(int)a; break;
      case 10: { u32 fb = r[2]; float fl; memcpy(&fl, &fb, 4); got = bits((double)fl); break; }
    }
    ok = got==want || ((op<=3 || op==10) && isnan_bits(got) && isnan_bits(want));   /* a NaN need only be a NaN */
    if( op==9 ) ok = (u32)got==(u32)want;                                             /* the 32-bit result */
    n++;
    if( !ok && bad++ < 10 ) printf("FAIL op %lu: %08lx%08lx op %08lx%08lx = %08lx%08lx want %08lx%08lx\n", (unsigned long)op,
        (unsigned long)r[1], (unsigned long)r[2], (unsigned long)r[3], (unsigned long)r[4],
        (unsigned long)(got >> 32), (unsigned long)got, (unsigned long)(want >> 32), (unsigned long)want);
  }
  if( got_items!=0 || ferror(f) ) bad++;            /* a trailing partial record, or a read error */
  fclose(f);
  if( n==0 ){ printf("softfloat on the 68k: no vectors read\n"); return 10; }
  printf("softfloat on the 68k: %ld checks, %ld failures\n", n, bad);
  return bad != 0;
}
