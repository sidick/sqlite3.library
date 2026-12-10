/* A client of the link library (libsqlite3.a): no OpenLibrary, no library base, nothing but the standard API.
** libnix opens sqlite3.library at start-up and closes it at exit. Passes a library function by name as a
** destructor, which only works through the link library's stubs. */
#include <stdio.h>
#include <string.h>
#include "sqlite3.h"

int main(void)
{
  sqlite3 *db; sqlite3_stmt *st; char *z; int rc;
  sqlite3_int64 big = 0x123456789abcdefLL;
  if( sqlite3_open(":memory:", &db)!=SQLITE_OK ){ printf("open failed\n"); return 20; }
  if( sqlite3_exec(db, "CREATE TABLE t(a, b, c)", 0, 0, 0)!=SQLITE_OK
   || sqlite3_prepare_v2(db, "INSERT INTO t VALUES(?1, ?2, ?3)", -1, &st, 0)!=SQLITE_OK ){ printf("setup failed\n"); return 20; }
  z = sqlite3_mprintf("%s-%d", "text", 42);                /* allocated by the library ... */
  sqlite3_bind_text(st, 1, z, -1, sqlite3_free);           /* ... freed by it, through the bare name */
  sqlite3_bind_int64(st, 2, big);
  sqlite3_bind_double(st, 3, 2.5);
  rc = sqlite3_step(st);
  sqlite3_finalize(st);
  if( sqlite3_prepare_v2(db, "SELECT a, b, c * 2 FROM t", -1, &st, 0)!=SQLITE_OK || sqlite3_step(st)!=SQLITE_ROW ){
    printf("select failed\n"); return 20;
  }
  z = sqlite3_mprintf("%s %lld %g", sqlite3_column_text(st, 0), (long long)sqlite3_column_int64(st, 1), sqlite3_column_double(st, 2));
  printf("step %d: %s\n", rc, z);
  sqlite3_free(z);
  sqlite3_finalize(st);
  return sqlite3_close(db)==SQLITE_OK ? 0 : 20;
}
