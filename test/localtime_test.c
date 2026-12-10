#include <stdio.h>
#include <stdlib.h>
#include <time.h>
struct tm *ami_localtime(const time_t *);
int main(void){ long long bad=0,n=0; srand(7);
 for(long long i=0;i<3000000;i++){ time_t t = (time_t)(((long long)rand()<<31 ^ rand()) % 600000000000LL - 300000000000LL);   /* years -7500..11500 */ if(i<1000) t=(time_t)(i*86399-500000);
  struct tm a=*gmtime(&t), *b=ami_localtime(&t); n++;
  if(a.tm_sec!=b->tm_sec||a.tm_min!=b->tm_min||a.tm_hour!=b->tm_hour||a.tm_mday!=b->tm_mday||a.tm_mon!=b->tm_mon||a.tm_year!=b->tm_year||a.tm_wday!=b->tm_wday||a.tm_yday!=b->tm_yday){ if(bad++<3) printf("mismatch t=%lld\n",(long long)t);} }
 printf("%lld/%lld mismatches\n",bad,n); return bad!=0; }
