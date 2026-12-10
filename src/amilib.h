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
int amilib_vconfig(void *base, int op, va_list ap);
int amilib_shutdown(void *base);

/* Stack (src/lib_stack.c). A deep entry asks amilib_switch() whether the caller's stack is too
** short for SQLite, and if so amilib_run() calls fn(arg) on a stack of the library's own. */
int amilib_switch(void);
void amilib_run(void (*fn)(void *), void *arg);
void amilib_stack_init(void);
void amilib_stack_setting(void);         /* ENV:sqlite3/stack, read at start-up */
void amilib_stack_free_all(void);       /* when the library is expunged */

/* Opener tracking (src/lib_track.c). "base" is the library base the caller used: on the
** Amiga a private clone per OpenLibrary(); on the host, null, which tracks nothing. */
int amilib_open(void *base, const char *zFilename, sqlite3 **ppDb);
int amilib_open16(void *base, const void *zFilename, sqlite3 **ppDb);
int amilib_open_v2(void *base, const char *zFilename, sqlite3 **ppDb, int flags, const char *zVfs);
int amilib_close(void *base, sqlite3 *db);
int amilib_close_v2(void *base, sqlite3 *db);

typedef struct Tracked Tracked;
typedef struct OpenerState { int unused; } OpenerState;   /* an opener's identity; its connections are in lib_track.c's list */
OpenerState *amilib_state(void *base);        /* defined by the platform: lib_main.c, or the host stub */
int amilib_tracked(OpenerState *st);
void amilib_reap(OpenerState *st, int dead);  /* close (or, dead, abandon) every connection an opener left open */
void amilib_recover(void);                    /* roll back what abandoned connections left on disk */
int amilib_recover_pending(void);             /* for the tests: something is queued for amilib_recover */

#endif
