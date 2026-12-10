/* A program that dies in the middle of a write, then another that uses the same database.
** Run both in one session, so the library stays loaded between them:
**     lib_dead write DB   opens the library and a transaction, then exits without closing anything
**     lib_dead check DB   must find the lock released and the write rolled back
** AmigaOS never tells a library an opener has gone; the library finds out by looking.
**
** The writer also leaves destructors behind (a function's, and a bound value's on a statement it never
** finalized). Its code is unloaded once it exits, so the library must not call them: if one ran, it
** would leave DB.destroyed behind (or crash, its code already overwritten). The write is large enough
** that pages reach the file, so the rollback has to come from the journal on disk. */
#include <stdio.h>
#include <string.h>
#include <proto/exec.h>
#include <proto/dos.h>
#include "sqlite3.h"
#include "version.h"

struct Library *SQLite3Base;
static char gMark[300];

static void destroyed(void *p)
{
  BPTR f = Open((STRPTR)gMark, MODE_NEWFILE);
  (void)p;
  if( f ) Close(f);
}
static void fn(sqlite3_context *c, int n, sqlite3_value **v){ sqlite3_result_int(c, 1); }

int main(int argc, char **argv)
{
  sqlite3 *db; sqlite3_stmt *st; int rc, n;
  if( argc < 3 ) return 10;
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ){ printf("cannot open sqlite3.library\n"); return 20; }
  snprintf(gMark, sizeof(gMark), "%s.destroyed", argv[2]);
  rc = sqlite3_open(argv[2], &db);
  if( rc ){ printf("open: %d\n", rc); return 20; }
  if( !strcmp(argv[1], "write") ){
    sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS t(x)", 0, 0, 0);
    sqlite3_exec(db, "DELETE FROM t; INSERT INTO t VALUES(1)", 0, 0, 0);
    DeleteFile((STRPTR)gMark);
    sqlite3_create_function_v2(db, "f", 0, SQLITE_UTF8, 0, fn, 0, 0, destroyed);
    sqlite3_exec(db, "PRAGMA cache_size=2", 0, 0, 0);
    rc = sqlite3_exec(db, "BEGIN; INSERT INTO t VALUES(2);"
                          " WITH RECURSIVE n(i) AS (SELECT 1 UNION ALL SELECT i+1 FROM n WHERE i<200)"
                          " INSERT INTO t SELECT randomblob(500) FROM n", 0, 0, 0);
    if( sqlite3_prepare_v2(db, "SELECT ?", -1, &st, 0)==SQLITE_OK ){
      static char blob[16];
      sqlite3_bind_blob(st, 1, blob, sizeof(blob), destroyed);   /* left unfinalized */
    }
    printf("write: transaction open (rc %d), now exiting without closing\n", rc);
    return 0;                                   /* no sqlite3_close, no CloseLibrary */
  }
  sqlite3_busy_timeout(db, 0);
  rc = sqlite3_exec(db, "INSERT INTO t VALUES(3)", 0, 0, 0);
  printf("check: insert rc %d (0 = the dead program's lock is gone)\n", rc);
  sqlite3_prepare_v2(db, "SELECT count(*), max(x) FROM t", -1, &st, 0);
  sqlite3_step(st);
  n = sqlite3_column_int(st, 0);
  printf("check: %d rows, max %d (2 rows, max 3: the unfinished insert of 2 was rolled back)\n", n, sqlite3_column_int(st, 1));
  rc = (rc==0 && n==2 && sqlite3_column_int(st, 1)==3) ? 0 : 5;
  { BPTR l = Lock((STRPTR)gMark, SHARED_LOCK);
    printf("check: the dead program's destructors %s\n", l ? "WERE CALLED (its code is gone)" : "were not called");
    if( l ){ UnLock(l); rc = 5; } }
  sqlite3_finalize(st);
  sqlite3_close(db);
  CloseLibrary(SQLite3Base);
  printf(rc ? "check: FAILED\n" : "check: ok\n");
  return rc;
}
