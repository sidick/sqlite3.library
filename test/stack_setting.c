/* The library stack's size setting (ENV:sqlite3/stack). Run with a small stack: SQL functions the
** program gives SQLite run on the library's stack, and this one reports how much of it is free there.
**
**     stack_setting MIN_KB MAX_KB     succeeds if the free stack in the callback is in that range
**     stack_setting set VALUE         sets ENV:sqlite3/stack (before the library is loaded)
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <exec/tasks.h>
#include <dos/dosextens.h>
#include <dos/var.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "version.h"

struct Library *SQLite3Base;

static void freestack(sqlite3_context *ctx, int argc, sqlite3_value **argv)
{
  char here;
  struct Task *t = FindTask(0);
  sqlite3_result_int(ctx, (int)((ULONG)&here - (ULONG)t->tc_SPLower));
}

/* A minimal boot volume (copperline --run) has no ENV:; make one in RAM: */
static int set(const char *value)
{
  struct Process *pr = (struct Process *)FindTask(0);
  APTR win = pr->pr_WindowPtr;
  BPTR l;
  pr->pr_WindowPtr = (APTR)-1;
  if( (l = Lock((STRPTR)"ENV:", SHARED_LOCK)) ) UnLock(l);
  else{
    if( (l = CreateDir((STRPTR)"RAM:ENV")) ) UnLock(l);      /* or it is there already */
    if( (l = Lock((STRPTR)"RAM:ENV", SHARED_LOCK)) && !AssignLock((STRPTR)"ENV", l) ) UnLock(l);
  }
  if( (l = CreateDir((STRPTR)"ENV:sqlite3")) ) UnLock(l);
  pr->pr_WindowPtr = win;
  return SetVar((STRPTR)"sqlite3/stack", (STRPTR)value, -1, GVF_GLOBAL_ONLY) ? 0 : 20;
}

int main(int argc, char **argv)
{
  sqlite3 *db; sqlite3_stmt *st; int kb = -1, kb2 = -1, ok;
  if( argc < 3 ) return 10;
  if( !strcmp(argv[1], "set") ) return set(argv[2]);
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ){ printf("cannot open sqlite3.library\n"); return 20; }
  if( sqlite3_open(":memory:", &db)==SQLITE_OK
   && sqlite3_create_function(db, "freestack", 0, SQLITE_UTF8, 0, freestack, 0, 0)==SQLITE_OK
   && sqlite3_prepare_v2(db, "SELECT freestack()", -1, &st, 0)==SQLITE_OK ){
    if( sqlite3_step(st)==SQLITE_ROW ) kb = sqlite3_column_int(st, 0) / 1024;
    sqlite3_reset(st);                        /* twice: the second call reuses a kept stack */
    if( sqlite3_step(st)==SQLITE_ROW ) kb2 = sqlite3_column_int(st, 0) / 1024;
    sqlite3_finalize(st);
  }
  sqlite3_close(db);
  CloseLibrary(SQLite3Base);
  ok = kb >= atoi(argv[1]) && kb <= atoi(argv[2]) && kb2 >= atoi(argv[1]) && kb2 <= atoi(argv[2]);
  printf("free stack in a callback: %d KB, then %d KB (want %s to %s): %s\n", kb, kb2, argv[1], argv[2], ok ? "ok" : "FAILED");
  return ok ? 0 : 5;
}
