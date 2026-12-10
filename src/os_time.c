/* localtime() for SQLite's date functions.
**
** AmigaDOS keeps no time zone: the clock shows the local time, and os_time_ms() takes it as UTC,
** so datetime('now') reads as the machine's clock. localtime is therefore the same conversion
** as gmtime, and 'localtime' modifiers leave the time alone. This replaces the C library's, which
** drags in the time-zone database, environment lookups, locks and a per-process reentrancy
** structure that a shared library has no startup code to set up. */
#include <time.h>

#ifndef AMI_LOCALTIME            /* renamed by test/localtime_test.c to compare with gmtime() */
#define AMI_LOCALTIME localtime
#endif

struct tm *AMI_LOCALTIME(const time_t *pt)
{
  static struct tm tm;                   /* SQLite calls this under its own mutex */
  long long t = (long long)*pt;
  long long days = t / 86400, rem = t % 86400;
  long long z, era, doe, yoe, y, doy, mp;
  if( rem<0 ){ rem += 86400; days--; }
  tm.tm_hour = (int)(rem / 3600);
  tm.tm_min = (int)(rem % 3600 / 60);
  tm.tm_sec = (int)(rem % 60);
  tm.tm_wday = (int)((days + 4) % 7);
  if( tm.tm_wday<0 ) tm.tm_wday += 7;
  /* civil from days (Howard Hinnant's algorithm) */
  z = days + 719468;
  era = (z>=0 ? z : z-146096) / 146097;
  doe = z - era * 146097;
  yoe = (doe - doe/1460 + doe/36524 - doe/146096) / 365;
  y = yoe + era * 400;
  doy = doe - (365*yoe + yoe/4 - yoe/100);
  mp = (5*doy + 2) / 153;
  tm.tm_mday = (int)(doy - (153*mp+2)/5 + 1);
  tm.tm_mon = (int)(mp<10 ? mp+2 : mp-10);       /* 0..11 */
  tm.tm_year = (int)(y + (tm.tm_mon<2) - 1900);
  {
    static const int before[] = { 0,31,59,90,120,151,181,212,243,273,304,334 };
    int yy = tm.tm_year + 1900;
    int leap = (yy%4==0 && (yy%100!=0 || yy%400==0));
    tm.tm_yday = before[tm.tm_mon] + tm.tm_mday - 1 + (leap && tm.tm_mon>=2);
  }
  tm.tm_isdst = 0;
  return &tm;
}
