/* A program that dies in the middle of a write, then another that uses the same database.
** Run both in one session, so the library stays loaded between them:
**     lib_dead write DB   opens the library and a transaction, then exits without closing anything
**     lib_dead check DB   must find the lock released and the write rolled back
** AmigaOS never tells a library an opener has gone; the library finds out by looking. */
#include <stdio.h>
#include <string.h>
#include <proto/exec.h>
#include "sqlite3.h"
#include "version.h"

struct Library *SQLite3Base;

int main(int argc, char **argv)
{
  sqlite3 *db; sqlite3_stmt *st; int rc, n;
  if( argc < 3 ) return 10;
  if( !(SQLite3Base = OpenLibrary("sqlite3.library", LIB_VERSION)) ){ printf("cannot open sqlite3.library\n"); return 20; }
  rc = sqlite3_open(argv[2], &db);
  if( rc ){ printf("open: %d\n", rc); return 20; }
  if( !strcmp(argv[1], "write") ){
    sqlite3_exec(db, "CREATE TABLE IF NOT EXISTS t(x)", 0, 0, 0);
    sqlite3_exec(db, "DELETE FROM t; INSERT INTO t VALUES(1)", 0, 0, 0);
    rc = sqlite3_exec(db, "BEGIN; INSERT INTO t VALUES(2)", 0, 0, 0);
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
  sqlite3_finalize(st);
  sqlite3_close(db);
  CloseLibrary(SQLite3Base);
  printf(rc ? "check: FAILED\n" : "check: ok\n");
  return rc;
}
