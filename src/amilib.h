/* Shared by the generated library entries (build/gen/lib_entries.c) and the
** hand-written code behind them. Includes upstream's header, not the client one:
** inside the library the real functions are called directly. */
#ifndef AMILIB_H
#define AMILIB_H

#include <stdarg.h>
#include <string.h>
#include "sqlite3.h"

#ifdef __mc68000__
#  include <exec/types.h>
#  define REG(r) __asm(#r)
#else
typedef unsigned int ULONG;          /* host build, for the ABI test */
#  define REG(r)
#endif

/* A double crosses the boundary as two ULONGs, high then low. */
static __inline double amilib_dbl(ULONG hi, ULONG lo)
{
  sqlite3_uint64 b = ((sqlite3_uint64)hi << 32) | lo;
  double d;
  memcpy(&d, &b, 8);
  return d;
}
static __inline ULONG amilib_dhi(double d){ sqlite3_uint64 b; memcpy(&b, &d, 8); return (ULONG)(b >> 32); }
static __inline ULONG amilib_dlo(double d){ sqlite3_uint64 b; memcpy(&b, &d, 8); return (ULONG)(b & 0xffffffffUL); }

/* Hand-written pieces (src/lib_overrides.c). The generator names the first
** three after the entry; the others replace a plain call (OVERRIDE in genif.py). */
int amilib_sqlite3_db_vconfig(sqlite3 *db, int op, va_list ap);
int amilib_sqlite3_vtab_vconfig(sqlite3 *db, int op, va_list ap);
void amilib_sqlite3_vlog(int iErrCode, const char *zFormat, va_list ap);
int amilib_vconfig(int op, va_list ap);
int amilib_shutdown(void);

#endif
